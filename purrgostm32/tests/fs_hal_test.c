/*
 * Хост-тест App/Src/port/{fs_hal,logger,fattime}.c (шаги 9.1.4, 9.1.5): чтение и запись через purrgo/fs_hal.h,
 * сохранение конфигурации ядра и лог на SD с настоящим FatFs на образе FAT16 (диск и питание карты подменены файлом).
 * Тест пишет в образ: перед каждым запуском создавать заново. Образ (нужны dosfstools и mtools):
 *   cd /tmp && dd if=/dev/zero of=fs_hal_test.img bs=1M count=16 && mkfs.vfat -F 16 fs_hal_test.img
 *   export MTOOLS_SKIP_CHECK=1; mmd -i fs_hal_test.img ::/PURRGO ::/PURRGO/MAPS ::/PURRGO/MAPS/BY
 *   printf 'LOG=1\r\nSD_LOG=0\r\nLAST_UTC=2026-12-10\r\n' > cfg; mcopy -i fs_hal_test.img cfg ::/PURRGO/PURRGO.CFG
 *   cp cfg readme.txt; mcopy -i fs_hal_test.img readme.txt ::/PURRGO/MAPS/readme.txt
 *   head -c 70000 /dev/urandom > a.mlp; mcopy -i fs_hal_test.img a.mlp ::/PURRGO/MAPS/BY/a.mlp
 * Сборка и запуск (из каталога purrgostm32):
 *   gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -I ../include -I App/Inc/drv -I App/Inc/port \
 *       -I Middlewares/FatFs tests/fs_hal_test.c App/Src/port/fs_hal.c App/Src/port/fs_cache.c App/Src/port/logger.c App/Src/port/fattime.c \
 *       Middlewares/FatFs/ff.c Middlewares/FatFs/ffsystem.c Middlewares/FatFs/ffunicode.c ../src/core/sys/config.c \
 *       ../src/core/sys/utc_clock.c ../src/core/sys/purrgo_time.c ../src/core/sys/purrgo_format.c \
 *       -ffunction-sections -Wl,--gc-sections -o /tmp/fs_hal_test && /tmp/fs_hal_test /tmp/fs_hal_test.img
 */
#include "purrgo/fs_hal.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ff.h"
#include "diskio.h"
#include "purrgo/hw_fault.h"
#include "sd_drv.h"
#include "log.h"
#include "logger_port.h"
#include "fs_stats.h"
#include "fs_port.h"
#include "purrgo/config.h"
#include "purrgo/logger.h"
#include <stdarg.h>

static const char *s_path = "fs_hal_test.img";
static FILE *img; static bool on; static int power_cycles; static int disk_reads;
bool purrgo_sd_power_on(void){ if(!on){ img=fopen(s_path,"r+b"); on=img!=NULL; power_cycles++;} return on; }
void purrgo_sd_power_off(void){ if(on){ fclose(img); on=false;} }
bool purrgo_sd_is_on(void){ return on; }
static bool card_seen = true;
bool purrgo_sd_card_seen(void){ return card_seen; }
/* Шаг 9.1.19: отказы узла SD (hw_fault.h): счётчики вместо настоящего модуля. */
static int faults, clears; static bool fault_active;
void purrgo_hw_fault(purrgo_hw_t hw, const char *fmt, ...){ (void)fmt; if(hw==PURRGO_HWF_SD){ faults++; fault_active=true; } }
void purrgo_hw_fault_clear(purrgo_hw_t hw){ if(hw==PURRGO_HWF_SD){ clears++; fault_active=false; } }
bool purrgo_hw_fault_active(purrgo_hw_t hw){ return hw==PURRGO_HWF_SD && fault_active; }
DSTATUS disk_status(BYTE p){(void)p; return on?0:STA_NOINIT;}
DSTATUS disk_initialize(BYTE p){return disk_status(p);}
DRESULT disk_read(BYTE p, BYTE*b, LBA_t s, UINT c){(void)p; if(!on) return RES_NOTRDY; disk_reads++; fseek(img,(long)s*512,SEEK_SET); return fread(b,512,c,img)==c?RES_OK:RES_ERROR;}
DRESULT disk_write(BYTE p,const BYTE*b,LBA_t s,UINT c){(void)p; if(!on) return RES_NOTRDY; fseek(img,(long)s*512,SEEK_SET); return fwrite(b,512,c,img)==c?RES_OK:RES_ERROR;}
DRESULT disk_ioctl(BYTE p,BYTE cmd,void*b){(void)p; if(cmd==GET_SECTOR_SIZE){*(WORD*)b=512;return RES_OK;} if(cmd==GET_BLOCK_SIZE){*(DWORD*)b=1;return RES_OK;} if(cmd==GET_SECTOR_COUNT){*(LBA_t*)b=32768;return RES_OK;} return RES_OK;}
static uint32_t now_ms;
uint32_t purrgo_system_time_ms(void){ return now_ms; }
static purrgo_log_sink_t sink;
void purrgo_log_set_sink(purrgo_log_sink_t f){ sink=f; }
void purrgo_log_v(const char *fmt, va_list ap){ char l[160]; int n=vsnprintf(l,sizeof l-2,fmt,ap); if(n<0)return; if(n>(int)sizeof l-3)n=(int)sizeof l-3;
  while(n>0&&(l[n-1]=='\r'||l[n-1]=='\n'))n--;
  l[n++]='\r'; l[n++]='\n'; if(sink) sink(l,(size_t)n); }
bool purrgo_supply_storage_blocked(void){ return false; }
void purrgo_logger_set_mode(track_logger_mode_t m){ (void)m; }
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n",__LINE__,#c); fails++; } }while(0)
static int fails=0;
static uint32_t slurp(const char *path, char *out, uint32_t size){ purrgo_file_t *f=purrgo_fs_open(path,FS_READ); uint32_t n=0;
  if(f){ n=purrgo_fs_read(f,(uint8_t*)out,size-1); purrgo_fs_close(f);} out[n]=0; return n; }
static bool put(purrgo_file_t *f, const char *t){ return purrgo_fs_write(f,(const uint8_t*)t,(uint32_t)strlen(t))==strlen(t); }

/* Шаг 9.1.19: отказ SD (карта не отвечает, мусорный том, карты нет), отключение и проба. */
static void test_node(void){
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());
  faults=0; clears=0; fault_active=false;
  /* Карта не отвечает при включении, Detect говорит: на месте - отказ. */
  const char *saved=s_path; s_path="no_such_image.img";
  CHECK(!purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(faults==1 && fault_active);
  /* Карты нет (Detect): отказа нет, эпизод закрыт. */
  card_seen=false; CHECK(!purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(faults==1 && !fault_active && clears==1);
  card_seen=true; s_path=saved;
  /* Карта снова работает: успешное монтирование закрывает эпизод. */
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(!fault_active);
  /* Отключение: карта обесточена, обращения не включают её и не шумят отказами, проба возвращает. */
  purrgo_fs_node_disable(); CHECK(purrgo_fs_is_disabled()); CHECK(!purrgo_sd_is_on());
  int pc=power_cycles, f0=faults;
  CHECK(!purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(!purrgo_fs_open(purrgo_fs_get_config_path(),FS_READ));
  CHECK(!purrgo_sd_is_on() && power_cycles==pc && faults==f0);
  CHECK(purrgo_fs_node_probe()); CHECK(!purrgo_fs_is_disabled()); CHECK(!purrgo_sd_is_on());   /* после пробы карта выключена */
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path()));
  /* Проба при мёртвой карте: false, новый отказ, узел остаётся рабочим для следующей пробы. */
  purrgo_fs_node_disable(); s_path="no_such_image.img"; f0=faults;
  CHECK(!purrgo_fs_node_probe()); CHECK(faults==f0+1); CHECK(!purrgo_sd_is_on());
  s_path=saved; purrgo_fs_node_disable(); CHECK(purrgo_fs_node_probe()); fault_active=false;
}

static void test_write(void){
  char t[256]; uint32_t sz=0;
  purrgo_file_t *f=purrgo_fs_open("0:/PURRGO/T.TMP",FS_WRITE_CREATE); CHECK(f);
  CHECK(put(f,"one\n")); CHECK(purrgo_fs_sync(f)); CHECK(!purrgo_fs_write_no_space()); CHECK(purrgo_fs_close(f));
  CHECK(purrgo_fs_replace("0:/PURRGO/T.TMP","0:/PURRGO/T.TXT")); CHECK(!purrgo_fs_exists("0:/PURRGO/T.TMP"));
  CHECK(!purrgo_fs_replace("0:/PURRGO/NOPE.TMP","0:/PURRGO/T.TXT")); CHECK(purrgo_fs_exists("0:/PURRGO/T.TXT"));
  f=purrgo_fs_open("0:/PURRGO/T.TXT",FS_WRITE_APPEND); CHECK(f); CHECK(put(f,"two\nxxx\n"));
  CHECK(purrgo_fs_size(f,&sz) && sz==12); CHECK(!purrgo_fs_truncate(f,13)); CHECK(purrgo_fs_truncate(f,8)); CHECK(put(f,"3\n"));
  CHECK(purrgo_fs_seek(f,1000)); CHECK(purrgo_fs_size(f,&sz) && sz==10);   /* seek за конец не растит файл */
  CHECK(purrgo_fs_close(f)); slurp("0:/PURRGO/T.TXT",t,sizeof t); CHECK(strcmp(t,"one\ntwo\n3\n")==0);
  f=purrgo_fs_open("0:/PURRGO/T.TXT",FS_READ); CHECK(f); CHECK(!put(f,"z")); CHECK(!purrgo_fs_truncate(f,0)); purrgo_fs_close(f);
  FILINFO fi; CHECK(f_stat("0:/PURRGO/T.TXT",&fi)==FR_OK); CHECK((fi.fdate>>9)+1980==2026);

  static purrgo_config_t saved;
  CHECK(purrgo_config_load()); app_config.tz_offset_minutes=120; app_config.last_utc_epoch=850000000u;
  CHECK(purrgo_config_save()); saved=app_config; CHECK(purrgo_config_load()); CHECK(memcmp(&saved,&app_config,sizeof saved)==0);
  CHECK(!purrgo_fs_exists("0:/PURRGO/PURRGO.CFG.TMP"));
}

static void test_sd_log(void){
  static char t[8192];
  CHECK(purrgo_logger_sd_next_ms(now_ms)==UINT32_MAX);
  purrgo_logger_sd_set_enabled(true); purrgo_logger_write("first %d",1); CHECK(purrgo_logger_sd_next_ms(now_ms)==0);
  purrgo_logger_sd_service(now_ms); CHECK(purrgo_logger_sd_next_ms(now_ms)==2000);
  now_ms+=2000; purrgo_logger_sd_service(now_ms); CHECK(purrgo_logger_sd_next_ms(now_ms)==8000);
  now_ms+=8000; purrgo_logger_sd_service(now_ms); CHECK(purrgo_logger_sd_next_ms(now_ms)==UINT32_MAX); /* всё на карте */
  for(int i=0;i<200;i++) purrgo_logger_write("overflow line %03d ..........................",i);
  purrgo_logger_write("last\r\n"); purrgo_logger_sd_shutdown(); CHECK(!purrgo_logger_sd_enabled()); CHECK(!purrgo_sd_is_on());
  slurp("0:/PURRGO/LOGS/LOG.TXT",t,sizeof t); CHECK(strstr(t,"=== PURRGO log")); CHECK(strstr(t,"first 1\r\n"));
  CHECK(strstr(t,"messages dropped")); CHECK(strstr(t,"=== PURRGO power off"));
  purrgo_logger_sd_set_enabled(true); purrgo_logger_sd_service(now_ms); purrgo_logger_sd_set_enabled(false); CHECK(!purrgo_sd_is_on());
  slurp("0:/PURRGO/LOGS/LOG.OLD",t,sizeof t); CHECK(strstr(t,"first 1"));
}
/* Кэш, read-ahead и CLMT: случайное и последовательное чтение большого файла сверяется с образцом. */
static uint8_t pat(uint32_t i){ return (uint8_t)(i*31u + (i>>9)); }
static void check_reads(purrgo_file_t *f, uint32_t size){
  uint8_t b[1500]; uint32_t x=7;
  for(int it=0; it<2000; it++){ x=x*1664525u+1013904223u; uint32_t off=(it&1)?(x>>3)%size:(uint32_t)it*700u%size, len=1+(x>>11)%sizeof b;
    CHECK(purrgo_fs_seek(f,off)); uint32_t exp=len<size-off?len:size-off; CHECK(purrgo_fs_read(f,b,len)==exp);
    for(uint32_t i=0;i<exp;i++) if(b[i]!=pat(off+i)){ CHECK(0); return; } }
}
static void test_cache(void){
  const uint32_t size=400000u+123u; static uint8_t chunk[1000];
  purrgo_file_t *f=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_WRITE_CREATE); CHECK(f);
  for(uint32_t o=0;o<size;){ uint32_t n=size-o<sizeof chunk?size-o:sizeof chunk; for(uint32_t i=0;i<n;i++) chunk[i]=pat(o+i); CHECK(purrgo_fs_write(f,chunk,n)==n); o+=n; }
  CHECK(purrgo_fs_read(f,chunk,1)==0); CHECK(purrgo_fs_close(f));
  f=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_READ); CHECK(f);
  check_reads(f,size);
  purrgo_fs_set_read_ahead(f,8); check_reads(f,size);
  purrgo_fs_set_adaptive_read_ahead(f,200); check_reads(f,size);
  static uint8_t arena[200*520+4096] __attribute__((aligned(8)));
  CHECK(purrgo_fs_cache_bytes(8)==0); CHECK(purrgo_fs_cache_bytes(200)<=sizeof arena);
  CHECK(purrgo_fs_cache_attach(arena,sizeof arena,200)); check_reads(f,size);
  CHECK(purrgo_fs_seek(f,0)); purrgo_fs_read(f,chunk,1000); int r=disk_reads;
  CHECK(purrgo_fs_seek(f,0)); purrgo_fs_read(f,chunk,1000); CHECK(disk_reads==r);   /* из кэша */
  purrgo_fs_cache_detach(); check_reads(f,size);
  /* Мягкая парковка (9.1.11b): файл на чтение открыт, питание снимается по простою, позиция и кэш сохраняются. */
  CHECK(purrgo_fs_seek(f,0)); CHECK(purrgo_fs_read(f,chunk,1000)==1000);
  CHECK(purrgo_fs_next_ms(now_ms)==PURRGO_FS_PARK_TIMEOUT_MS);   /* открытый на чтение файл парковке не мешает */
  now_ms+=PURRGO_FS_PARK_TIMEOUT_MS; purrgo_fs_service(now_ms); CHECK(!purrgo_sd_is_on());
  CHECK(purrgo_fs_next_ms(now_ms)==UINT32_MAX);
  { const int pc=power_cycles, dr=disk_reads;
    CHECK(purrgo_fs_seek(f,0)); CHECK(purrgo_fs_read(f,chunk,1000)==1000);
    for(uint32_t i=0;i<1000;i++) if(chunk[i]!=pat(i)){ CHECK(0); break; }
    CHECK(!purrgo_sd_is_on() && disk_reads==dr && power_cycles==pc);   /* кэш: карту не будит */
    CHECK(purrgo_fs_seek(f,300000)); CHECK(purrgo_fs_read(f,chunk,1000)==1000);
    for(uint32_t i=0;i<1000;i++) if(chunk[i]!=pat(300000u+i)){ CHECK(0); break; }
    CHECK(purrgo_sd_is_on() && power_cycles==pc+1);                    /* промах: карта включилась, том тот же */
    CHECK(!purrgo_fs_take_card_changed()); }
  CHECK(purrgo_fs_next_ms(now_ms)==PURRGO_FS_PARK_TIMEOUT_MS);
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());                    /* подсказка тоже паркует мягко */
  CHECK(purrgo_fs_close(f)); CHECK(purrgo_sd_is_on());                 /* закрытие обращается к тому: карта включена */
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on()); CHECK(purrgo_fs_next_ms(now_ms)==UINT32_MAX);   /* файлов нет: жёсткая */
  f=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_READ); CHECK(f);
  CHECK(purrgo_fs_close(f));
  CHECK(purrgo_fs_next_ms(now_ms)==PURRGO_FS_PARK_TIMEOUT_MS);
  now_ms+=PURRGO_FS_PARK_TIMEOUT_MS-1; purrgo_fs_service(now_ms); CHECK(purrgo_sd_is_on());
  now_ms+=1; purrgo_fs_service(now_ms); CHECK(!purrgo_sd_is_on()); CHECK(purrgo_fs_next_ms(now_ms)==UINT32_MAX);
}

/* Серийный номер тома в образе (FAT16, том с сектора 0, смещение 0x27) меняется на лету: карту "вынули и вставили другую". */
static void flip_vol_id(void){ FILE*g=fopen(s_path,"r+b"); CHECK(g); if(!g) return; uint8_t v[4]; fseek(g,0x27,SEEK_SET); CHECK(fread(v,4,1,g)==1);
  for(int i=0;i<4;i++){ v[i]^=0xFFu; }
  fseek(g,0x27,SEEK_SET); CHECK(fwrite(v,4,1,g)==1); fclose(g); }
static void test_card_swap(void){
  static uint8_t b[1000]; uint32_t sz=0;
  purrgo_file_t*f=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_READ); CHECK(f);
  CHECK(purrgo_fs_read(f,b,1000)==1000);
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());   /* мягкая парковка с открытым файлом */
  flip_vol_id();                                      /* карта сменилась */
  CHECK(purrgo_fs_seek(f,200000)); CHECK(purrgo_fs_read(f,b,1000)==0);   /* промах: карта другая, чтение отказано */
  CHECK(purrgo_fs_take_card_changed()); CHECK(!purrgo_fs_take_card_changed());
  CHECK(!purrgo_sd_is_on()); CHECK(!purrgo_fs_size(f,&sz)); CHECK(!purrgo_fs_close(f)); CHECK(purrgo_fs_next_ms(now_ms)==UINT32_MAX);
  f=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_READ); CHECK(f);   /* новая карта монтируется заново */
  CHECK(purrgo_fs_seek(f,200000)); CHECK(purrgo_fs_read(f,b,1000)==1000);
  for(uint32_t i=0;i<1000;i++) if(b[i]!=pat(200000u+i)){ CHECK(0); break; }
  CHECK(!purrgo_fs_take_card_changed()); CHECK(purrgo_fs_close(f));
}

static void test_unmount(void){
  static uint8_t b[16];
  purrgo_file_t*r=purrgo_fs_open("0:/PURRGO/BIG.BIN",FS_READ); CHECK(r);
  purrgo_file_t*w=purrgo_fs_open("0:/PURRGO/OFF.TXT",FS_WRITE_CREATE); CHECK(w);
  CHECK(purrgo_fs_write(w,(const uint8_t*)"abc",3)==3);
  purrgo_fs_unmount();                                 /* перед POWER OFF: всё закрыто, карта без питания */
  CHECK(!purrgo_sd_is_on()); CHECK(!purrgo_fs_close(r)); CHECK(!purrgo_fs_take_card_changed());
  purrgo_fs_unmount(); CHECK(!purrgo_sd_is_on());      /* повторный вызов безвреден */
  w=purrgo_fs_open("0:/PURRGO/OFF.TXT",FS_READ); CHECK(w);   /* записанное на месте */
  CHECK(purrgo_fs_read(w,b,16)==3); CHECK(memcmp(b,"abc",3)==0); CHECK(purrgo_fs_close(w));
}

int main(int argc, char **argv){
  if (argc > 1) s_path = argv[1];
  CHECK(!purrgo_fs_exists("0:/PURRGO/NOPE.BIN"));
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path()));
  CHECK(purrgo_fs_open("0:/PURRGO/NOPE.BIN",FS_READ)==NULL);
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
  purrgo_fs_stats_take(NULL);   /* счётчики профилировки (9.1.11): сброс, затем открытие и чтение a.mlp */
  f=purrgo_fs_open("0:/PURRGO/MAPS/BY/a.mlp",FS_READ); CHECK(f); CHECK(purrgo_fs_size(f,&sz)&&sz==70000);
  uint8_t*all=malloc(70000); uint32_t tot=0; for(;;){ uint32_t r=purrgo_fs_read(f,all+tot,4096); tot+=r; if(r<4096)break; } CHECK(tot==70000);
  uint8_t h1[16],h2[16]; CHECK(purrgo_fs_seek(f,0)); purrgo_fs_read(f,h1,16); purrgo_fs_seek(f,35000); purrgo_fs_read(f,h2,16);
  CHECK(memcmp(h2,all+35000,16)==0); CHECK(memcmp(h1,all,16)==0);
  free(all);
  { purrgo_fs_stats_t st; purrgo_fs_stats_take(&st);
    CHECK(st.opens==1); CHECK(st.reads>=19); CHECK(st.read_bytes>=70000+32);   /* 18 чтений по 4096 + хвост + 2 по 16 байт */
    CHECK(st.misses>=1 && st.miss_sectors>=st.misses);
    purrgo_fs_stats_take(&st); CHECK(st.opens==0 && st.reads==0 && st.misses==0); }   /* take сбрасывает */
  /* слоты: открыть 14 файлов, 15-й отказ */
  purrgo_file_t*fs[15]; int ok=0; for(int i=0;i<15;i++){ fs[i]=purrgo_fs_open(purrgo_fs_get_config_path(),FS_READ); if(fs[i])ok++; } printf("opened %d of 15\n",ok);
  CHECK(ok==13);   /* FF_FS_LOCK = 14 открытых объектов, один (a.mlp) уже открыт */ for(int i=0;i<15;i++) if(fs[i]) purrgo_fs_close(fs[i]);
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());   /* f ещё открыт на чтение: мягкая парковка, файл жив */
  CHECK(purrgo_fs_close(f)); CHECK(purrgo_sd_is_on());   /* закрытие включило карту */
  purrgo_fs_idle_hint(); CHECK(!purrgo_sd_is_on());
  CHECK(purrgo_fs_exists(purrgo_fs_get_config_path())); CHECK(purrgo_sd_is_on()); CHECK(power_cycles==3);
  test_write();
  test_sd_log();
  test_cache();
  test_card_swap(); test_unmount();
  test_node();
  printf("%s (%d fails)\n",fails?"FAILED":"ALL OK",fails); return fails!=0;
}
