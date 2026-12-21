#if !defined(_WIN32) && !defined(__DJGPP__)
#define _POSIX_C_SOURCE 200809L
#endif
#include "moviemst.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#ifdef __DJGPP__
#include <fcntl.h>
#endif

int ascii_casecmp(const char *a,const char *b){
    while(*a&&*b){int c=tolower((unsigned char)*a)-tolower((unsigned char)*b);if(c)return c;a++;b++;}
    return (unsigned char)*a-(unsigned char)*b;
}

int reserved_device_name(const char *path){
    const char *base=path+strlen(path);size_t len,i;char device[16];
    while(base>path&&base[-1]!='/'&&base[-1]!='\\')base--;
    len=strcspn(base,".");
    while(len&&base[len-1]==' ')len--;
    if(!len||len>=sizeof(device))return 0;
    for(i=0;i<len;i++)device[i]=(char)toupper((unsigned char)base[i]);
    device[len]=0;
    if(!strcmp(device,"CON")||!strcmp(device,"PRN")||!strcmp(device,"AUX")||!strcmp(device,"NUL")||
       !strcmp(device,"CLOCK$")||!strcmp(device,"CONIN$")||!strcmp(device,"CONOUT$"))return 1;
    if(len==4&&(!strncmp(device,"COM",3)||!strncmp(device,"LPT",3))&&device[3]>='0'&&device[3]<='9')return 1;
    return 0;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <wchar.h>
#include <io.h>
static WCHAR *wide_path(const char *s){
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,NULL,0);
    WCHAR *w;
    if(!n){errno=EINVAL;return NULL;}
    w=try_mem((size_t)n*sizeof(WCHAR));
    if(!w){errno=ENOMEM;return NULL;}
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,w,n);
    return w;
}
static char *utf8_path(const WCHAR *w){
    int n=WideCharToMultiByte(CP_UTF8,0,w,-1,NULL,0,NULL,NULL);
    char *s=mem(n);WideCharToMultiByte(CP_UTF8,0,w,-1,s,n,NULL,NULL);return s;
}
FILE *file_open(const char *path,const char *mode){
    WCHAR *w,m[16];FILE *f;size_t i;
    if(reserved_device_name(path)){errno=EINVAL;return NULL;}
    w=wide_path(path);if(!w)return NULL;
    for(i=0;mode[i]&&i<15;i++)m[i]=(unsigned char)mode[i];m[i]=0;
    f=_wfopen(w,m);free(w);return f;
}
int file_remove(const char *path){WCHAR *w=wide_path(path);int n;if(!w)return -1;n=_wremove(w);free(w);return n;}
int file_rename(const char *from,const char *to){WCHAR *a=wide_path(from),*b=wide_path(to);int n;if(!a||!b){free(a);free(b);return -1;}n=_wrename(a,b);free(a);free(b);return n;}
int file_replace(const char *from,const char *to){
    WCHAR *a=wide_path(from),*b=wide_path(to);int ok=0;
    if(a&&b)ok=MoveFileExW(a,b,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
    free(a);free(b);return ok?0:-1;
}
int path_type(const char *path){
    WCHAR *w;DWORD flags,err;
    if(reserved_device_name(path)){errno=EINVAL;return PATH_OTHER;}
    w=wide_path(path);if(!w)return -1;
    flags=GetFileAttributesW(w);err=GetLastError();free(w);
    if(flags==INVALID_FILE_ATTRIBUTES){errno=(err==ERROR_FILE_NOT_FOUND||err==ERROR_PATH_NOT_FOUND)?ENOENT:EACCES;return -1;}
    if(flags&FILE_ATTRIBUTE_DEVICE)return PATH_OTHER;
    return flags&FILE_ATTRIBUTE_DIRECTORY?PATH_DIR:PATH_FILE;
}
int session_lock_acquire(void){
    static HANDLE lock_handle=INVALID_HANDLE_VALUE;
    if(lock_handle!=INVALID_HANDLE_VALUE)return 1;
    lock_handle=CreateFileW(L"MOVIEMST.LCK",GENERIC_READ|GENERIC_WRITE,0,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_HIDDEN|FILE_FLAG_DELETE_ON_CLOSE,NULL);
    return lock_handle!=INVALID_HANDLE_VALUE;
}
#else
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
FILE *file_open(const char *path,const char *mode){
    if(reserved_device_name(path)){errno=EINVAL;return NULL;}
    return fopen(path,mode);
}
int file_remove(const char *path){return remove(path);}
int file_rename(const char *from,const char *to){return rename(from,to);}
int path_type(const char *path){
    struct stat st;
    if(reserved_device_name(path)){errno=EINVAL;return PATH_OTHER;}
    if(stat(path,&st))return -1;
    return S_ISDIR(st.st_mode)?PATH_DIR:S_ISREG(st.st_mode)?PATH_FILE:PATH_OTHER;
}
#ifdef __DJGPP__
int file_replace(const char *from,const char *to){
    char folder[512],name[512],backup[512];int i,exists=path_type(to)>=0;
    if(!exists){if(errno!=ENOENT)return -1;return rename(from,to);}
    path_split(to,folder,name);
    for(i=1;i<1000;i++){
        char slot[16];snprintf(slot,sizeof(slot),"_MMB%04d.TMP",i);
        if(!path_join(backup,folder[0]?folder:".",slot))return -1;
        if(path_type(backup)<0&&errno==ENOENT)break;
    }
    if(i==1000||rename(to,backup)!=0)return -1;
    if(rename(from,to)!=0){(void)rename(backup,to);return -1;}
    (void)remove(backup);return 0;
}
#else
int file_replace(const char *from,const char *to){
    if(rename(from,to)!=0)return -1;
    dir_sync(to);return 0;
}
#endif
int session_lock_acquire(void){return 1;}
#endif

int file_commit(FILE *f){
    int fd;
    if(!f||ferror(f)||fflush(f)!=0)return 0;
#ifdef _WIN32
    fd=_fileno(f);
    if(fd>=0&&_commit(fd)!=0)return 0;
#else
    fd=fileno(f);
    if(fd>=0&&fsync(fd)!=0&&errno!=EINVAL
#ifdef ENOSYS
       &&errno!=ENOSYS
#endif
#ifdef ENOTSUP
       &&errno!=ENOTSUP
#endif
    )return 0;
#endif
    return 1;
}

void dir_sync(const char *path){
#if !defined(_WIN32) && !defined(__DJGPP__)
    char folder[512],name[512];int fd;
    path_split(path,folder,name);
    fd=open(folder[0]?folder:".",O_RDONLY);
    if(fd>=0){(void)fsync(fd);close(fd);}
#else
    (void)path;
#endif
}

FILE *atomic_open(const char *path,char tmp[512],char *error){
    char folder[512],name[512];const char *ext;int i,type;
    if(strlen(path)>490){strcpy(error,"File path is too long.");return NULL;}
    path_split(path,folder,name);ext=strrchr(name,'.');
    if(ext&&(!ascii_casecmp(ext,".tmp")||!ascii_casecmp(ext,".old")||!ascii_casecmp(ext,".bak"))){
        strcpy(error,"Reserved backup or temporary file extension.");return NULL;
    }
    type=path_type(path);
    if((type>=0&&type!=PATH_FILE)||(type<0&&errno!=ENOENT)){
        strcpy(error,"Target is not a regular file or cannot be accessed.");return NULL;
    }
    for(i=1;i<1000;i++){
        char slot[16];FILE *f;
        snprintf(slot,sizeof(slot),"_MMT%04d.TMP",i);
        if(!path_join(tmp,folder[0]?folder:".",slot)){strcpy(error,"File path is too long.");return NULL;}
        if(path_type(tmp)>=0||errno!=ENOENT)continue;
        f=file_open(tmp,"wb");
        if(!f){strcpy(error,"Cannot create a temporary file.");return NULL;}
        return f;
    }
    strcpy(error,"Too many temporary files in this folder.");return NULL;
}

int atomic_commit(FILE *f,const char *tmp,const char *path){
    int ok=file_commit(f);
    if(fclose(f)!=0)ok=0;
    if(!ok||file_replace(tmp,path)!=0){file_remove(tmp);return 0;}
    return 1;
}

int path_join(char *out,const char *folder,const char *name){
    size_t n=strlen(folder),m=strlen(name);int slash=n&&folder[n-1]!='/'&&folder[n-1]!='\\';
    if(n+m+slash>=512)return 0;
    memmove(out,folder,n);if(slash)out[n++]='/';memmove(out+n,name,m+1);return 1;
}
void path_split(const char *path,char *folder,char *name){
    const char *base=path+strlen(path);size_t n;
    while(base>path&&base[-1]!='/'&&base[-1]!='\\')base--;
    strcpy(name,base);n=(size_t)(base-path);
    while(n>1&&path[n-1]=='/'&&!(n==3&&path[1]==':'))n--;
    while(n>1&&path[n-1]=='\\'&&!(n==3&&path[1]==':'))n--;
    memcpy(folder,path,n);folder[n]=0;
}
void path_parent(char *path){
    size_t n=strlen(path),root=(n>=2&&path[1]==':')?3:1;
    while(n>root&&(path[n-1]=='/'||path[n-1]=='\\'))path[--n]=0;
    while(n>root&&path[n-1]!='/'&&path[n-1]!='\\')path[--n]=0;
    if(n>root)path[--n]=0;
}
#ifndef __DJGPP__
static unsigned int utf8_step(const unsigned char **src){
    const unsigned char *p=*src;unsigned int c=*p++;int k=0,i;
    if(c<128){*src=p;return c;}
    if(c>=0xc2&&c<=0xdf){c&=31;k=1;}
    else if(c>=0xe0&&c<=0xef){c&=15;k=2;}
    else if(c>=0xf0&&c<=0xf4){c&=7;k=3;}
    else{*src=p;return '?';}
    for(i=0;i<k;i++){if((p[i]&192)!=128){*src=p;return '?';}c=(c<<6)|(p[i]&63);}
    if((k==1&&c<128)||(k==2&&(c<2048||(c>=0xd800&&c<=0xdfff)))||(k==3&&(c<65536||c>0x10ffff))){*src=p;return '?';}
    *src=p+k;return c;
}
static unsigned int compose_nfd(unsigned int base,unsigned int mark){
    if(mark==0x0327){if(base=='C')return 0xc7;if(base=='c')return 0xe7;if(base=='S')return 0x15e;if(base=='s')return 0x15f;}
    if(mark==0x0306){if(base=='G')return 0x11e;if(base=='g')return 0x11f;}
    if(mark==0x0307){if(base=='I')return 0x130;}
    if(mark==0x0308){if(base=='A')return 0xc4;if(base=='a')return 0xe4;if(base=='E')return 0xcb;if(base=='e')return 0xeb;if(base=='I')return 0xcf;if(base=='i')return 0xef;if(base=='O')return 0xd6;if(base=='o')return 0xf6;if(base=='U')return 0xdc;if(base=='u')return 0xfc;if(base=='y')return 0xff;}
    if(mark==0x0301){if(base=='A')return 0xc1;if(base=='a')return 0xe1;if(base=='E')return 0xc9;if(base=='e')return 0xe9;if(base=='I')return 0xcd;if(base=='i')return 0xed;if(base=='O')return 0xd3;if(base=='o')return 0xf3;if(base=='U')return 0xda;if(base=='u')return 0xfa;}
    if(mark==0x0300){if(base=='A')return 0xc0;if(base=='a')return 0xe0;if(base=='E')return 0xc8;if(base=='e')return 0xe8;if(base=='I')return 0xcc;if(base=='i')return 0xec;if(base=='O')return 0xd2;if(base=='o')return 0xf2;if(base=='U')return 0xd9;if(base=='u')return 0xf9;}
    if(mark==0x0302){if(base=='A')return 0xc2;if(base=='a')return 0xe2;if(base=='E')return 0xca;if(base=='e')return 0xea;if(base=='I')return 0xce;if(base=='i')return 0xee;if(base=='O')return 0xd4;if(base=='o')return 0xf4;if(base=='U')return 0xdb;if(base=='u')return 0xfb;}
    if(mark==0x0303){if(base=='A')return 0xc3;if(base=='a')return 0xe3;if(base=='N')return 0xd1;if(base=='n')return 0xf1;if(base=='O')return 0xd5;if(base=='o')return 0xf5;}
    if(mark==0x030a){if(base=='A')return 0xc5;if(base=='a')return 0xe5;}
    return 0;
}
#endif
void path_display(const char *path,char *out,size_t cap){
    if(!cap)return;
#ifdef __DJGPP__
    strncpy(out,path,cap-1);out[cap-1]=0;
#else
    /* Filenames remain UTF-8 for I/O; normalize macOS NFD marks for display. */
    const unsigned char *p=(const unsigned char*)path;size_t n=0;
    while(*p&&n+1<cap){
        unsigned int c=utf8_step(&p);int v;
        while(*p){const unsigned char *next=p;unsigned int mark=utf8_step(&next),composed=compose_nfd(c,mark);if(!composed)break;c=composed;p=next;}
        v=from_unicode(c);out[n++]=(char)(v>=32?v:'?');
    }out[n]=0;
#endif
}
void desktop_path(char *out){
#ifdef _WIN32
    WCHAR path[MAX_PATH];
    if(SUCCEEDED(SHGetFolderPathW(NULL,CSIDL_DESKTOPDIRECTORY,NULL,SHGFP_TYPE_CURRENT,path))){char *u=utf8_path(path);if(strlen(u)<512){strcpy(out,u);free(u);return;}free(u);}
    strcpy(out,"C:/");
#elif defined(__DJGPP__)
    const char *custom=getenv("WRDESK");
    if(custom&&strlen(custom)<512&&path_type(custom)==PATH_DIR){strcpy(out,custom);return;}
    if(path_type("D:/")==PATH_DIR){strcpy(out,"D:/");return;}
    if(!getcwd(out,512))strcpy(out,"C:/");
#else
    const char *base=getenv("HOME");
    if(base&&path_join(out,base,"Desktop")&&path_type(out)==PATH_DIR)return;
    if(!getcwd(out,512))strcpy(out,"/");
#endif
}
void executable_folder(const char *argv0,char *out){
    char base[512];out[0]=0;
#ifdef _WIN32
    {WCHAR module[MAX_PATH];DWORD n=GetModuleFileNameW(NULL,module,MAX_PATH);
        if(n>0&&n<MAX_PATH){char *u=utf8_path(module);if(strlen(u)<512)path_split(u,out,base);free(u);if(out[0])return;}}
#endif
    if(argv0&&strlen(argv0)<512)path_split(argv0,out,base);
}
int destination_path(char *out,const char *folder,const char *name,const char *extension,char *error){
    char filename[512];const char *ext;size_t n=strlen(name),i;
    if(!n||n>=sizeof(filename)-5||name[n-1]==' '||name[n-1]=='.'){strcpy(error,"Enter a file name, for example SCRIPT.SEN.");return 0;}
    for(i=0;i<n;i++)if((unsigned char)name[i]<32||strchr("/\\:*?<>|\"",name[i])){strcpy(error,"Enter only a file name. Browse folders or use F3 for a full path.");return 0;}
    strcpy(filename,name);ext=strrchr(filename,'.');
    if(ext&&ascii_casecmp(ext,extension)){snprintf(error,256,"Use the %s file extension.",extension);return 0;}
    if(!ext){strcat(filename,extension);ext=strrchr(filename,'.');}
    if(ext==filename){strcpy(error,"Enter a name before the file extension.");return 0;}
    if(!ascii_casecmp(filename,"KURTAR.SEN")||!ascii_casecmp(filename,"KURTAR.TMP")||!ascii_casecmp(filename,"KURTAR.OLD")||!ascii_casecmp(filename,"KURTAR.BAK")){
        strcpy(error,"KURTAR.SEN is reserved for automatic recovery.");return 0;
    }
    if(reserved_device_name(filename)){strcpy(error,"That name is reserved by DOS/Windows. Choose another name.");return 0;}
#ifdef __DJGPP__
    if(!_use_lfn(folder)){
        if(ext-filename>8||strlen(ext)>4){strcpy(error,"This drive supports only DOS 8.3 names, for example SCRIPT.SEN.");return 0;}
        for(i=0;filename[i];i++){if(strchr(" +,;=[]",filename[i])||(filename[i]=='.'&&filename+i!=ext)){strcpy(error,"Use a short DOS file name without spaces or extra dots.");return 0;}filename[i]=(char)toupper((unsigned char)filename[i]);}
    }
#endif
    if(path_type(folder)!=PATH_DIR){strcpy(error,"The destination folder does not exist or cannot be read.");return 0;}
    if(!path_join(out,folder,filename)){strcpy(error,"File path is too long.");return 0;}
    return 1;
}
int file_matches(const char *name,int filter){
    const char *ext=strrchr(name,'.');
    if(filter==2)return 1;
    if(!ext)return 0;
    if(filter>=3&&filter<=6){const char *extensions[]={".sen",".pdf",".txt",".ftn"};return !ascii_casecmp(ext,extensions[filter-3]);}
    if(filter==0)return !ascii_casecmp(ext,".sen")||!ascii_casecmp(ext,".bak");
    return !ascii_casecmp(ext,".fountain")||!ascii_casecmp(ext,".ftn")||!ascii_casecmp(ext,".fou")||!ascii_casecmp(ext,".txt");
}
void files_free(FileEntry *entries,int count){int i;for(i=0;i<count;i++)free(entries[i].name);free(entries);}
static int add_entry(FileEntry **entries,int *count,int *capacity,const char *name,int directory,int filter){
    if(!strcmp(name,".")||!strcmp(name,"..")||(!directory&&!file_matches(name,filter)))return 1;
    if(*count==8192)return 0;
    if(*count==*capacity){int cap=*capacity?*capacity*2:32;FileEntry *next=mem(cap*sizeof(FileEntry));if(*count)memcpy(next,*entries,*count*sizeof(FileEntry));free(*entries);*entries=next;*capacity=cap;}
    (*entries)[*count].name=dupstr(name);(*entries)[(*count)++].directory=directory;return 1;
}
static int entry_compare(const void *left,const void *right){const FileEntry *a=left,*b=right;if(a->directory!=b->directory)return b->directory-a->directory;return ascii_casecmp(a->name,b->name);}
int files_list(const char *path,FileEntry **entries,int *count,int filter,char *error){
    FileEntry *list=NULL;int n=0,capacity=0,ok=1;
#ifdef _WIN32
    char pattern[512];WCHAR *w;WIN32_FIND_DATAW item;HANDLE handle;
    if(!path_join(pattern,path,"*")){strcpy(error,"Folder path is too long.");return 0;}
    w=wide_path(pattern);if(!w){strcpy(error,"Invalid folder path.");return 0;}
    handle=FindFirstFileW(w,&item);free(w);
    if(handle==INVALID_HANDLE_VALUE){if(GetLastError()!=ERROR_FILE_NOT_FOUND){strcpy(error,"Cannot read this folder.");return 0;}}
    else{do{char *name=utf8_path(item.cFileName);ok=add_entry(&list,&n,&capacity,name,(item.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0,filter);free(name);if(!ok)break;}while(FindNextFileW(handle,&item));if(ok&&GetLastError()!=ERROR_NO_MORE_FILES)ok=0;FindClose(handle);}
#else
    DIR *dir=opendir(path);struct dirent *entry;
    if(!dir){strcpy(error,"Cannot read this folder.");return 0;}
    while((entry=readdir(dir))!=NULL){char full[512];int type;if(!path_join(full,path,entry->d_name))continue;type=path_type(full);if(type<0)continue;if(!add_entry(&list,&n,&capacity,entry->d_name,type==PATH_DIR,filter)){ok=0;break;}}
    closedir(dir);
#endif
    if(!ok){files_free(list,n);strcpy(error,"Folder is unreadable or has too many entries (limit 8192).");return 0;}
    if(n>1)qsort(list,n,sizeof(FileEntry),entry_compare);
    *entries=list;*count=n;return 1;
}
int drive_roots(char roots[26][4]){
    int n=0,i;
#ifdef _WIN32
    DWORD drives=GetLogicalDrives();for(i=0;i<26;i++)if(drives&(1UL<<i)){roots[n][0]=(char)('A'+i);strcpy(roots[n++]+1,":/");}
#elif defined(__DJGPP__)
    const char *mac=getenv("MMMAC");
    for(i=2;i<26;i++){
        char letter=(char)('A'+i),path[4]={letter,':','/',0};
        if(mac&&letter!='D'&&letter!='E'&&letter!='F')continue;
        if(path_type(path)==PATH_DIR)strcpy(roots[n++],path);
    }
#else
    (void)i;strcpy(roots[n++],"/");
#endif
    return n;
}
