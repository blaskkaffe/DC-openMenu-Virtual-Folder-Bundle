/* kosfat_test: KallistiOS's FAT driver with this repo's patches on a card in a file, and sd_saves.c on it. See run.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <kos/fs.h>
#include <kos/blockdev.h>
#include <fat/fs_fat.h>
#include <sys/stat.h>
static vfs_handler_t *H; int nmmgr_handler_add(nmmgr_handler_t*h){H=(vfs_handler_t*)h;return 0;} int nmmgr_handler_remove(nmmgr_handler_t*h){(void)h;return 0;}
static int fails;
#define CHECK(c) do{if(!(c)){printf("FAIL %d: %s errno %d\n",__LINE__,#c,errno);fails++;}}while(0)
static int in(kos_blockdev_t*d){return 0;}

/* the calls sd_saves.c makes, on the driver */
static struct { struct dirent e; char room[300]; } kde;
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
static const char* sp(const char*q){return q+3;}
static void* hs[16];
static int k_open(const char*q,int m,...){for(int i=1;i<16;i++)if(!hs[i]){hs[i]=H->open(H,sp(q),m);return hs[i]?i:-1;}return -1;}
static long k_read(int f,void*b,size_t n){return H->read(hs[f],b,n);} static long k_write(int f,const void*b,size_t n){return H->write(hs[f],b,n);}
static int k_close(int f){int r=H->close(hs[f]);hs[f]=0;return r;}
static int k_stat(const char*q,struct stat*s){return H->stat(H,sp(q),s,0);} static int k_mkdir(const char*q,int m){return H->mkdir(H,sp(q));} static int k_unlink(const char*q){return H->unlink(H,sp(q));}
static void* k_opendir(const char*q){return H->open(H,sp(q),O_RDONLY|O_DIR);}
static struct dirent* k_readdir(void*d){const dirent_t*e=H->readdir(d);if(!e)return 0;strcpy(kde.e.d_name,e->name);return &kde.e;}
static int k_closedir(void*d){return H->close(d);}
#define SDS_ROOT "/sd"
#define open k_open
#define read k_read
#define write k_write
#define close k_close
#define stat(a,b) k_stat(a,b)
#define mkdir k_mkdir
#define unlink k_unlink
#define DIR void
#define opendir k_opendir
#define readdir k_readdir
#define closedir k_closedir
#define img sds_img
#define image sds_image
#include "sd_saves.c"
#undef img
#undef open
#undef stat
/* a plain FAT32 card in a file */
static uint8_t* card; static uint64_t blocks;
static int cr(const kos_blockdev_t*d,uint64_t b,size_t n,void*x){memcpy(x,card+b*512,n*512);return 0;}
static int cw(const kos_blockdev_t*d,uint64_t b,size_t n,const void*x){memcpy(card+b*512,x,n*512);return 0;}
static uint64_t cc(const kos_blockdev_t*d){return blocks;}
static kos_blockdev_t cdev={NULL,9,in,in,cr,cw,cc,in};
static void go(int n, kos_blockdev_t* dv){
 static vf_file f[VF_MAX_FILES]; unsigned char*d;int sz; static uint8_t data[200*512];
 for(int i=0;i<n;i++){vf_file a;memset(&a,0,sizeof a);snprintf(a.name,13,"GAME_SAVE_%02d",i);a.blocks=1+i*3%20;a.time[0]=0x20;
  for(int k=0;k<(int)sizeof data;k++)data[k]=(uint8_t)(k*5+i+(k>>9));
  CHECK(sds_store(&a,data,a.blocks*512)==0);CHECK(sds_store(&a,data,a.blocks*512)==1);
  if(i%4==0){data[9]^=1;CHECK(sds_store(&a,data,a.blocks*512)==0);CHECK(sds_store(&a,data,a.blocks*512)==1);}}
 fs_fat_unmount("/sd");CHECK(fs_fat_mount("/sd",dv,FS_FAT_MOUNT_READWRITE)==0);
 sds_choose("/sd/OPENMENU/VMU",0);CHECK(sds_load()==0);int m=sds_list(f,VF_MAX_FILES);CHECK(m==n+(n+3)/4);
 for(int j=0;j<m;j++){int i=atoi(f[j].name+10);CHECK(sds_read(&f[j],&d,&sz)==0);int diff=0;for(int k=0;k<sz;k++)diff+=d[k]!=(uint8_t)(k*5+i+(k>>9));CHECK(diff<=1&&sz==(1+i*3%20)*512);free(d);}
 for(int j=0;j<m;j+=2)CHECK(sds_delete(&f[j])==0);
 CHECK(sds_load()==0&&sds_list(f,VF_MAX_FILES)==m/2);printf("%d saves kept, %d deleted\n",m,m-m/2);sds_close();}

#undef read
#undef write
#undef close
#undef mkdir
#undef unlink
#undef opendir
#undef readdir
#undef closedir
/* a model of the card: folders with files, names long and short */
typedef struct{char p[300];uint8_t seed;int n;int live;}mf;static mf m[4000];static int mn;
static void name(char*o,int r){static const char*const ab="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-()";int k=0,l=r%5==0?1+rand()%8:r%5==1?200:9+rand()%60;
 sprintf(o,"%d",rand()%1000);k=strlen(o);if(r%5==0){k=k>8?8:k;while(k<l)o[k++]="ABCDEFGH01"[rand()%10];}else while(k<l)o[k++]=ab[rand()%strlen(ab)];if(o[k-1]==' ')o[k-1]='x';strcpy(o+k,r%2?".mp3":".DCI");}
static uint8_t w[70000],q[70000];static void fill(uint8_t*b,int s,int n){for(int i=0;i<n;i++)b[i]=(uint8_t)(i*(s|1)+(i>>8));}
static int chk(mf*f){void*h=H->open(H,f->p,O_RDONLY);if(!h)return 1;int r=H->read(h,q,sizeof q);H->close(h);fill(w,f->seed,f->n);return r!=f->n||memcmp(q,w,f->n);}
static int fuzz(int seed,int ops,int dirs){srand(seed);char d[8][60];mn=0;for(int i=0;i<dirs;i++){if(i)sprintf(d[i],i%2?"/DIR%d":"/A long folder name %d",i);else d[0][0]=0;if(i)CHECK(H->mkdir(H,d[i])==0);}
 for(int o=0;o<ops&&fails<20;o++){int live=0;for(int i=0;i<mn;i++)live+=m[i].live;int r=rand()%100;
  if(r<60&&mn<3990&&live<900){mf*f=&m[mn];char t[260];name(t,rand());sprintf(f->p,"%s/%s",d[dirs>1&&rand()%10?1+rand()%(dirs-1):0],t);int dup=0;for(int i=0;i<mn;i++)dup|=m[i].live&&!strcasecmp(m[i].p,f->p);if(dup)continue;
   struct stat s;CHECK(H->stat(H,f->p,&s,0)!=0);f->seed=rand();f->n=rand()%9000;fill(w,f->seed,f->n);void*h=H->open(H,f->p,O_WRONLY|O_CREAT|O_TRUNC);if(!h){if(errno==ENOSPC)continue;printf("create %s errno %d\n",f->p,errno);fails++;continue;}CHECK(H->write(h,w,f->n)==f->n);H->close(h);f->live=1;mn++;}
  else if(live){int i;do i=rand()%mn;while(!m[i].live);if(r<85){if(H->unlink(H,m[i].p)){printf("unlink %s errno %d\n",m[i].p,errno);fails++;}m[i].live=0;struct stat s;CHECK(H->stat(H,m[i].p,&s,0)!=0);}else if(chk(&m[i])){printf("read %s errno %d\n",m[i].p,errno);fails++;}}
  if(o%200==0||o==ops-1)for(int k=0;k<dirs;k++){void*h=H->open(H,k?d[k]:"/",O_RDONLY|O_DIR);CHECK(h!=0);if(!h)continue;const dirent_t*e;int c=0,want=0;size_t l=strlen(d[k]);for(int i=0;i<mn;i++)want+=m[i].live&&!strncmp(m[i].p,d[k],l)&&!strchr(m[i].p+l+1,'/');
    while((e=H->readdir(h))&&c<100000){if(e->attr&O_DIR||e->name[0]=='.')continue;char t[400];sprintf(t,"%s/%s",d[k],e->name);int f=0;for(int i=0;i<mn;i++)f+=m[i].live&&!strcasecmp(m[i].p,t)&&m[i].n==e->size;if(f!=1){printf("listed %s (%d)\n",t,f);fails++;break;}c++;}H->close(h);if(c!=want){printf("%s: %d listed of %d\n",k?d[k]:"/",c,want);fails++;}}}
 for(int i=0;i<mn;i++)if(m[i].live&&chk(&m[i])){printf("at the end %s\n",m[i].p);fails++;break;}int live=0;for(int i=0;i<mn;i++)live+=m[i].live;return live;}
int main(int argc,char**argv){
  fs_fat_init();
 for(int a=1;a<argc;a++){FILE*g=fopen(argv[a],"rb");fseek(g,0,SEEK_END);long s=ftell(g);rewind(g);card=realloc(card,s);fread(card,1,s,g);fclose(g);blocks=s/512;
  CHECK(fs_fat_mount("/sd",&cdev,FS_FAT_MOUNT_READWRITE)==0);printf("%s: ",argv[a]);go(60,&cdev);{int L=fuzz(a,3000,5);printf("%s: %d files left, %d faults\n",argv[a],L,fails);}fs_fat_unmount("/sd");g=fopen(argv[a],"wb");fwrite(card,1,s,g);fclose(g);}
 puts(fails?"FAILED":"all ok");return fails!=0;}
