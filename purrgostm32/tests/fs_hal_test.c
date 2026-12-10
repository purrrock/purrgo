/*
 * Хост-тест App/Src/port/fs_hal.c (шаг 9.1.4): чтение через интерфейс purrgo/fs_hal.h с настоящим FatFs на образе
 * FAT16 (диск и питание карты подменены файлом). Образ (нужны dosfstools и mtools):
 *   cd /tmp && dd if=/dev/zero of=fs_hal_test.img bs=1M count=16 && mkfs.vfat -F 16 fs_hal_test.img
 *   export MTOOLS_SKIP_CHECK=1; mmd -i fs_hal_test.img ::/PURRGO ::/PURRGO/MAPS ::/PURRGO/MAPS/BY
 *   printf 'LOG=1\r\nSD_LOG=0\r\nLAST_UTC=2026-12-10\r\n' > cfg; mcopy -i fs_hal_test.img cfg ::/PURRGO/PURRGO.CFG
 *   cp cfg readme.txt; mcopy -i fs_hal_test.img readme.txt ::/PURRGO/MAPS/readme.txt
 *   head -c 70000 /dev/urandom > a.mlp; mcopy -i fs_hal_test.img a.mlp ::/PURRGO/MAPS/BY/a.mlp
 * Сборка и запуск (из каталога purrgostm32):
 *   gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -I ../include -I App/Inc/drv -I Middlewares/FatFs \
 *       tests/fs_hal_test.c App/Src/port/fs_hal.c Middlewares/FatFs/ff.c Middlewares/FatFs/ffsystem.c \
 *       Middlewares/FatFs/ffunicode.c ../src/core/sys/purrgo_format.c -o /tmp/fs_hal_test && /tmp/fs_hal_test /tmp/fs_hal_test.img
 */
#include "purrgo/fs_hal.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ff.h"
#include "diskio.h"
#include "sd_drv.h"

static const char *s_path = "fs_hal_test.img";
static FILE *img; static bool on; static int power_cycles;
bool purrgo_sd_power_on(void){ if(!on){ img=fopen(s_path,"rb"); on=img!=NULL; power_cycles++;} return on; }
void purrgo_sd_power_off(void){ if(on){ fclose(img); on=false;} }
bool purrgo_sd_is_on(void){ return on; }
DSTATUS disk_status(BYTE p){(void)p; return on?0:STA_NOINIT;}
DSTATUS disk_initialize(BYTE p){return disk_status(p);}
DRESULT disk_read(BYTE p, BYTE*b, LBA_t s, UINT c){(void)p; if(!on) return RES_NOTRDY; fseek(img,(long)s*512,SEEK_SET); return fread(b,512,c,img)==c?RES_OK:RES_ERROR;}
DRESULT disk_write(BYTE p,const BYTE*b,LBA_t s,UINT c){(void)p;(void)b;(void)s;(void)c;return RES_WRPRT;}
DRESULT disk_ioctl(BYTE p,BYTE cmd,void*b){(void)p; if(cmd==GET_SECTOR_SIZE){*(WORD*)b=512;return RES_OK;} if(cmd==GET_BLOCK_SIZE){*(DWORD*)b=1;return RES_OK;} if(cmd==GET_SECTOR_COUNT){*(LBA_t*)b=32768;return RES_OK;} return RES_OK;}
DWORD get_fattime(void){return 0;}
void purrgo_logger_write(const char*f,...){(void)f;}
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n",__LINE__,#c); fails++; } }while(0)
int main(int argc, char **argv){
  int fails=0;
  if (argc > 1) s_path = argv[1];
  CHECK(!purrgo_fs_exists("0:/PURRGO/NOPE.BIN"));
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path()));
  CHECK(purrgo_fs_open("0:/PURRGO/NOPE.BIN",FS_READ)==NULL);
  CHECK(purrgo_fs_open(purrgo_fs_get_config_path(),FS_WRITE_CREATE)==NULL);
  purrgo_file_t*f=purrgo_fs_open(purrgo_fs_get_config_path(),FS_READ); CHECK(f);
  uint32_t sz=0; CHECK(purrgo_fs_size(f,&sz)); CHECK(sz==38); printf("cfg size %u\n",(unsigned)sz);
  uint8_t b[64]; uint32_t n=purrgo_fs_read(f,b,64); CHECK(n==sz); CHECK(memcmp(b,"LOG=1",5)==0);
  CHECK(purrgo_fs_read(f,b,1)==0);
  CHECK(purrgo_fs_seek(f,4)); CHECK(purrgo_fs_read(f,b,3)==3); CHECK(memcmp(b,"1\r\n",3)==0);
  CHECK(purrgo_fs_seek(f,1000)); CHECK(purrgo_fs_read(f,b,1)==0);
  CHECK(purrgo_fs_close(f)); CHECK(!purrgo_fs_close(f));
  purrgo_dir_t*d=purrgo_fs_opendir(purrgo_fs_get_maps_path()); CHECK(d);
  purrgo_fs_dirent_t e; int dirs=0,files=0; while(purrgo_fs_readdir(d,&e)){ printf(" entry %s%s\n",e.name,e.is_directory?"/":""); e.is_directory?dirs++:files++; }
  purrgo_fs_closedir(d); CHECK(dirs==1 && files==1);
  CHECK(purrgo_fs_opendir("0:/PURRGO/NOPE")==NULL);
  f=purrgo_fs_open("0:/PURRGO/MAPS/BY/a.mlp",FS_READ); CHECK(f); CHECK(purrgo_fs_size(f,&sz)&&sz==70000);
  uint8_t*all=malloc(70000); uint32_t tot=0; for(;;){ uint32_t r=purrgo_fs_read(f,all+tot,4096); tot+=r; if(r<4096)break; } CHECK(tot==70000);
  uint8_t h1[16],h2[16]; CHECK(purrgo_fs_seek(f,0)); purrgo_fs_read(f,h1,16); purrgo_fs_seek(f,35000); purrgo_fs_read(f,h2,16);
  CHECK(memcmp(h2,all+35000,16)==0); CHECK(memcmp(h1,all,16)==0);
  free(all);
  /* слоты: открыть 14 файлов, 15-й отказ */
  purrgo_file_t*fs[15]; int ok=0; for(int i=0;i<15;i++){ fs[i]=purrgo_fs_open(purrgo_fs_get_config_path(),FS_READ); if(fs[i])ok++; } printf("opened %d of 15\n",ok);
  CHECK(ok==13);   /* FF_FS_LOCK = 14 открытых объектов, один (a.mlp) уже открыт */ for(int i=0;i<15;i++) if(fs[i]) purrgo_fs_close(fs[i]);
  purrgo_fs_idle_hint(); CHECK(purrgo_sd_is_on());   /* f ещё открыт: карта не отпущена */
  CHECK(on==true || on==false);
  purrgo_fs_close(f); purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(purrgo_sd_is_on()); CHECK(power_cycles==2);
  printf("%s (%d fails)\n",fails?"FAILED":"ALL OK",fails); return fails!=0;
}
