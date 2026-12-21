#include "moviemst.h"
#include "fontdata.h"
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* Stage CMap and page streams in memory: Windows msvcrt tmpfile() tries to
   create files in C:\ root and fails for non-administrator accounts. */
typedef struct { char *data; size_t len, cap; } Stream;

static void stream_write(Stream *s,const void *buf,size_t n){
    if(!n)return;
    if(s->len+n>s->cap){
        size_t cap=s->cap?s->cap*2:4096;char *next;
        while(cap<s->len+n)cap*=2;
        next=mem(cap);if(s->len)memcpy(next,s->data,s->len);
        free(s->data);s->data=next;s->cap=cap;
    }
    memcpy(s->data+s->len,buf,n);s->len+=n;
}
static void stream_puts(Stream *s,const char *text){stream_write(s,text,strlen(text));}
static void stream_printf(Stream *s,const char *fmt,...){
    char buf[512];va_list ap;int n;
    va_start(ap,fmt);n=vsnprintf(buf,sizeof(buf),fmt,ap);va_end(ap);
    if(n>0)stream_write(s,buf,(size_t)n<sizeof(buf)?(size_t)n:sizeof(buf)-1);
}
static void pdf_string(Stream *s,const char *text,int len){
    int i;stream_puts(s,"<");
    for(i=0;i<len;i++){
        unsigned char ch=(unsigned char)text[i];
        if(ch==240)ch='-';
        stream_printf(s,"00%02X",ch);
    }
    stream_puts(s,">");
}
static void pdf_text(Stream *s,int x,int y,const char *text,int len){
    int clamped=x<36?36:x;
    stream_printf(s,"BT /F1 12 Tf 1 0 0 1 %d.%d %d Tm ",clamped/10,clamped%10,y);
    pdf_string(s,text,len);
    stream_puts(s," Tj ET\n");
}
static void centered(Stream *s,int y,const char *text){
    int pos=0,len=(int)strlen(text);
    while(pos<len){
        int end=pos+60,next;if(end>len)end=len;next=end;
        if(end<len){int k=end;while(k>pos&&text[k]!=' ')k--;if(k>pos){end=k;next=k+1;}}
        pdf_text(s,3060-(end-pos)*36,y,text+pos,end-pos);pos=next;y-=16;
    }
}
static int valid_ttf_header(const unsigned char h[4]){
    return (h[0]==0&&h[1]==1&&h[2]==0&&h[3]==0)||!memcmp(h,"true",4)||!memcmp(h,"OTTO",4);
}
int export_pdf(const Doc *d,const char *path,const char *font,char *error){
    char tmp[512];FILE *f,*ttf;Layout l;long *offset,fontlen,xref;
    int title=d->title[0]!=0||d->author[0]!=0,pages,objects,i,p,ok=1;
    unsigned char buffer[4096],header[4];
    if(path_type(font)!=PATH_FILE||(ttf=file_open(font,"rb"))==NULL){strcpy(error,"FONT.TTF is missing. Keep it beside the program.");return 0;}
    if(fseek(ttf,0,SEEK_END)||(fontlen=ftell(ttf))<12||fontlen>16L*1024*1024||fseek(ttf,0,SEEK_SET)||
       fread(header,1,4,ttf)!=4||!valid_ttf_header(header)||fseek(ttf,0,SEEK_SET)){
        fclose(ttf);strcpy(error,"Cannot read a valid TrueType font file.");return 0;
    }
    f=atomic_open(path,tmp,error);if(!f){fclose(ttf);return 0;}
    layout_build(d,&l);pages=l.pages+title;objects=8+pages*2;offset=mem((size_t)(objects+1)*sizeof(long));
    fputs("%PDF-1.4\n%\342\343\317\323\n",f);
#define OBJECT(n) do { offset[(n)]=ftell(f);if(offset[(n)]<0||fprintf(f,"%d 0 obj\n",(n))<0)ok=0; } while(0)
    OBJECT(1);fputs("<< /Type /Catalog /Pages 2 0 R >>\nendobj\n",f);
    OBJECT(2);fprintf(f,"<< /Type /Pages /Count %d /Kids [",pages);for(i=0;i<pages;i++)fprintf(f,"%d 0 R ",9+i*2);fputs("] >>\nendobj\n",f);
    OBJECT(3);fputs("<< /Type /Font /Subtype /Type0 /BaseFont /CourierPrime-Regular /Encoding /Identity-H /DescendantFonts [4 0 R] /ToUnicode 8 0 R >>\nendobj\n",f);
    OBJECT(4);fputs("<< /Type /Font /Subtype /CIDFontType2 /BaseFont /CourierPrime-Regular /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor 5 0 R /DW 600 /CIDToGIDMap 6 0 R >>\nendobj\n",f);
    OBJECT(5);fputs("<< /Type /FontDescriptor /FontName /CourierPrime-Regular /Flags 33 /FontBBox [" FONT_BBOX "] /ItalicAngle 0 /Ascent 892 /Descent -257 /CapHeight 600 /StemV 80 /FontFile2 7 0 R >>\nendobj\n",f);
    OBJECT(6);fputs("<< /Length 512 >>\nstream\n",f);for(i=0;i<256;i++){fputc(font_gid[i]>>8,f);fputc(font_gid[i]&255,f);}fputs("\nendstream\nendobj\n",f);
    OBJECT(7);fprintf(f,"<< /Length %ld /Length1 %ld >>\nstream\n",fontlen,fontlen);
    {size_t n,total=0;while((n=fread(buffer,1,sizeof(buffer),ttf))>0){if(fwrite(buffer,1,n,f)!=n)ok=0;total+=n;}if(ferror(ttf)||total!=(size_t)fontlen)ok=0;}
    fclose(ttf);fputs("\nendstream\nendobj\n",f);
    {Stream map={0};
        stream_puts(&map,"/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n/CMapName /MovieMaster857 def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <00FF>\nendcodespacerange\n");
        for(p=0;p<256;p+=64){stream_puts(&map,"64 beginbfchar\n");for(i=p;i<p+64;i++)stream_printf(&map,"<%04X> <%04X>\n",i,unicode857[i]);stream_puts(&map,"endbfchar\n");}
        stream_puts(&map,"endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n");
        OBJECT(8);fprintf(f,"<< /Length %lu >>\nstream\n",(unsigned long)map.len);
        if(fwrite(map.data,1,map.len,f)!=map.len)ok=0;
        free(map.data);fputs("endstream\nendobj\n",f);
    }
    for(p=0;p<pages&&ok;p++){
        Stream content={0};
        if(title&&p==0){centered(&content,450,d->title);centered(&content,370,d->author);}
        else{
            int page=p+1-title;char number[16];
            for(i=0;i<l.n;i++){
                Row *r=l.r+i;
                if(r->page==page&&r->p>=0){
                    char part[60];int k;
                    for(k=r->start;k<r->end;k++)part[k-r->start]=(char)element_char(d->p[r->p].type,(unsigned char)d->p[r->p].text[k]);
                    pdf_text(&content,1080+r->indent*72,720-r->line*12,part,r->end-r->start);
                    if(d->numbering&&d->p[r->p].type==SCENE&&r->start==0){
                        char label[16];scene_label(d,r->p,label);
                        pdf_text(&content,1008-(int)strlen(label)*72,720-r->line*12,label,(int)strlen(label));
                    }
                }
            }
            snprintf(number,sizeof(number),"%d.",page);pdf_text(&content,5300,756,number,(int)strlen(number));
        }
        OBJECT(9+p*2);fprintf(f,"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents %d 0 R >>\nendobj\n",10+p*2);
        OBJECT(10+p*2);fprintf(f,"<< /Length %lu >>\nstream\n",(unsigned long)content.len);
        if(content.len&&fwrite(content.data,1,content.len,f)!=content.len)ok=0;
        free(content.data);fputs("\nendstream\nendobj\n",f);
    }
    xref=ftell(f);if(xref<0)ok=0;
    fprintf(f,"xref\n0 %d\n0000000000 65535 f \n",objects+1);
    for(i=1;i<=objects;i++)fprintf(f,"%010ld 00000 n \n",offset[i]);
    fprintf(f,"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n",objects+1,xref);
    free(offset);layout_free(&l);
    if(!ok){fclose(f);file_remove(tmp);strcpy(error,"PDF export failed.");return 0;}
    if(!atomic_commit(f,tmp,path)){strcpy(error,"PDF export failed.");return 0;}
    strcpy(error,"PDF exported with embedded Courier Prime.");return 1;
#undef OBJECT
}
