/* Codex: мелкие объекты C++ делят страницы; штатный трекер VDAC4 владеет каждой страницей.
 * Это убирает отдельный AllocHeader ядра у каждого узла списка мира.
 * Выделяет только игровой поток; конструкторы выполняются до его запуска.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "hmm_core.h"
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "hmm_platform.h"
/* Клод: pages[k] — только страницы со свободными местами. Прежде malloc шёл по цепочке от начала, пока не встретит свободную, а free искал опустевшую страницу
 * в той же цепочке. На плате страниц сотни (журнал: 192:85 64:50 32:41), и каждый шаг читал заголовок другой страницы в PSRAM, то есть промах кэша.
 * Codex: обе операции O(1); пустые страницы теперь общие для классов и списков Draw. */
typedef struct page {struct page *next,*prev;void *available;unsigned count,kind,pad;} page;
typedef union header {struct {page *owner;size_t size;} h;uint64_t alignment;} header;
/* Codex: измеренный отказ хеш-таблицы 20348 байт при 295184 свободных показывает,
 * что средние массивы нельзя перемежать со страницами Draw. 104 КиБ становятся
 * отдельной областью с объединением соседних свободных блоков. В 91 живые снимки
 * занимали 78336 байт, и прежние 88 КиБ не оставляли цельного места для снимка 9800 Б.
 * Она живёт до выгрузки модуля: таблицы ИИ переживают загрузку нового мира. */
typedef struct medium_block {size_t span,pad;header h;} medium_block;
#define MEDIUM_BYTES (104u*1024u)
#define MEDIUM_OWNER ((page*)(uintptr_t)1)
#define SCRATCH_OWNER ((page*)(uintptr_t)2)
/* Codex: после долгого пути страницы 4 и 3 КиБ не помещались в промежутки
 * 2880–4096 байт между страницами Draw. Мелкие объекты делят страницы по 2 КиБ. */
#define SMALL_PAGE_BYTES 2048u
extern void *hmm_scratch_take(size_t bytes);
extern void hmm_scratch_give(void);
extern void *hmm_gpu_heap_page(size_t bytes);
static uint8_t *medium_region;
size_t hmm_heap_mid_bytes,hmm_heap_mid_peak;
/* Клод (06.12.2026, сборка 178): средняя куча — несколько отрезков. Отрезок 0 — прежняя область 104 КиБ, живёт до выгрузки модуля.
 * Остальные дарят ступени спасения по отказу malloc (hmm_heap_donate): область звуков, петли с распаковщиком, арена спрайтов.
 * Прежде они уходили ядру, и мелкие долгоживущие объекты тут же дробили освобождённый кусок. Unreal NG с балластом, дробящим
 * кучу как на плате (тест 178b): после всех ступеней свободно 351 КБ, а самый большой кусок 9 КБ — vector на 13440 Б
 * не поместился, игра упала. В отрезки идут блоки от 4 КиБ; мельче — только когда ядро отказало. Соседние свободные блоки
 * сливаются. Подаренный отрезок с концом мира отслуживает (hmm_heap_world_end): обычные запросы его обходят, и как только он пуст,
 * отдаётся ядру. Не опустел до плана следующего мира — снова служит как обычный. */
/* block — блок ядра, как его вернул hmm_core->alloc (его и освобождать); base — начало, выровненное на 8. */
typedef struct {void *block;uint8_t *base;size_t bytes;unsigned char donated,retired;} segment;
#define SEGMENTS 8
static segment segments[SEGMENTS];static unsigned segment_count;
static void segment_add(void *block,size_t bytes,unsigned char donated){
    uint8_t *base=(uint8_t*)(((uintptr_t)block+7)&~(uintptr_t)7);bytes=(bytes-(size_t)(base-(uint8_t*)block))&~(size_t)7;
    segment *s=&segments[segment_count++];s->block=block;s->base=base;s->bytes=bytes;s->donated=donated;s->retired=0;
    medium_block *b=(medium_block*)base;b->span=bytes;b->h.h.size=0;
}
void hmm_heap_plan(void){
    for(unsigned i=0;i<segment_count;i++)segments[i].retired=0;
    if(medium_region)return;
    medium_region=hmm_core->alloc(MEDIUM_BYTES,ZM_MEM_PSRAM);
    if(medium_region&&segment_count<SEGMENTS)segment_add(medium_region,MEDIUM_BYTES,0);
}
/* Клод (178): лучший подходящий свободный блок по всем отрезкам; all=0 — без отслуживших. Назначает владельца и размер. */
static header *medium_find(size_t n,int all){
    if(n>SIZE_MAX/2)return 0;
    const size_t need=sizeof(medium_block)+((n+7)&~(size_t)7);
    medium_block *best=0;
    for(unsigned i=0;i<segment_count;i++){
        const segment *s=&segments[i];if(s->retired&&!all)continue;
        for(uint8_t *p=s->base;p<s->base+s->bytes;){
            medium_block *b=(medium_block*)p;
            if(!b->h.h.size&&b->span>=need&&(!best||b->span<best->span))best=b;
            p+=b->span;
        }
    }
    if(!best)return 0;
    const size_t rest=best->span-need;
    if(rest>=sizeof(medium_block)+8){
        medium_block *tail=(medium_block*)((uint8_t*)best+need);tail->span=rest;tail->h.h.size=0;best->span=need;
    }
    best->h.h.owner=MEDIUM_OWNER;best->h.h.size=n;
    hmm_heap_mid_bytes+=n;if(hmm_heap_mid_bytes>hmm_heap_mid_peak)hmm_heap_mid_peak=hmm_heap_mid_bytes;
    return &best->h;
}
static header *medium_take(size_t n){
    if(n<4096||n>65536)return 0;
    return medium_find(n,0);
}
static segment *medium_segment(const void *p){
    for(unsigned i=0;i<segment_count;i++){segment *s=&segments[i];if((const uint8_t*)p>=s->base&&(const uint8_t*)p<s->base+s->bytes)return s;}
    return 0;
}
/* Клод (178): отслуживший подаренный отрезок, если пуст, — ядру. */
static void segment_drop_if_empty(segment *s){
    const medium_block *b=(const medium_block*)s->base;
    if(!s->donated||!s->retired||b->h.h.size||b->span!=s->bytes)return;
    hmm_core->free(s->block);
    *s=segments[--segment_count];
}
static void medium_give(header *h){
    segment *s=medium_segment(h);
    hmm_heap_mid_bytes-=h->h.size;h->h.size=0;
    if(!s)return;
    for(uint8_t *p=s->base;p<s->base+s->bytes;){
        medium_block *b=(medium_block*)p;uint8_t *next=p+b->span;
        if(next<s->base+s->bytes&&!b->h.h.size&&!((medium_block*)next)->h.h.size)b->span+=((medium_block*)next)->span;
        else p=next;
    }
    segment_drop_if_empty(s);
}
/* Клод (178): ступень спасения дарит свой блок ядра (base — начало блока, как вернул hmm_core->alloc) средней куче.
 * 0 — не взят (нет места в таблице или блок мал), тогда вызывающий отдаёт его ядру сам. */
int hmm_heap_donate(void *base,size_t bytes){
    if(!base||segment_count>=SEGMENTS||bytes<8192)return 0;
    segment_add(base,bytes,1);
    return 1;
}
/* Клод (178): конец мира (hmm_release_for_world): подаренные отрезки отслуживают, пустые сразу уходят ядру. */
void hmm_heap_world_end(void){
    for(unsigned i=segment_count;i-->0;)if(segments[i].donated){segments[i].retired=1;segment_drop_if_empty(&segments[i]);}
}
/* Клод (178): самый большой свободный блок средней кучи — для строк отказа. */
static size_t medium_largest(void){
    size_t best=0;
    for(unsigned i=0;i<segment_count;i++){const segment *s=&segments[i];
        for(uint8_t *p=s->base;p<s->base+s->bytes;){const medium_block *b=(const medium_block*)p;if(!b->h.h.size&&b->span>best)best=b->span;p+=b->span;}}
    return best>sizeof(medium_block)?best-sizeof(medium_block):0;
}
/* Клод (178): выделение без ступеней спасения — для распаковщика, который ступень мира берёт изнутри malloc. Освобождается free(). */
static void *allocate(size_t n);
void *hmm_heap_quiet(size_t n){return allocate(n?n:1);}
/* Клод (178): объём средней кучи — для строк отказа и MEMR. */
size_t hmm_heap_segments_bytes(void){size_t n=0;for(unsigned i=0;i<segment_count;i++)n+=segments[i].bytes;return n;}
/* Клод (178): страница мелких объектов из средней кучи (ядро отказало) отдаётся туда же. */
static void page_free(void *p){
    if(medium_segment(p))medium_give((header*)p-1);else hmm_core->free(p);
}
static const unsigned capacities[]={8,16,24,32,40,48,64,80,96,128,192,256};
static page *pages[sizeof(capacities)/sizeof(*capacities)];
/* Codex: пустая страница подходит любому классу. Движение Trodo одновременно
 * добавляло до трёх страниц классов 128/192; четыре общие запасные страницы
 * заменяют выдачу/free при каждом кадре и не требуют нового куска PSRAM. */
static page *spare_pages;static unsigned spare_count;
size_t hmm_heap_small_bytes;
/* Codex: младшие биты владельца отмечают большой буфер из общей страницы.
 * Её полный размер сохраняется, чтобы после free вернуть тот же блок в пул. */
static int pooled(page *p){return ((uintptr_t)p&7)==3;}
static page *spare_take(size_t need,int buffer){
    /* Codex: буфер не занимает страницу с лишним местом больше четверти запроса.
     * Иначе палитры по 2 КиБ удерживали страницы Draw по 3336 Б; GateHell терял
     * более 5 КиБ минимума. Мелкие объекты заполняют всю страницу без этого ограничения. */
    page **best=0;for(page **at=&spare_pages;*at;at=&(*at)->next)if((*at)->pad>=need&&(!buffer||(*at)->pad-need<=need/4)&&(!best||(*at)->pad<(*best)->pad))best=at;
    if(!best)return 0;page *p=*best;*best=p->next;--spare_count;return p;
}
static void spare_give(page *p){
    if(spare_count<4){p->next=spare_pages;spare_pages=p;++spare_count;}
    else {hmm_heap_small_bytes-=p->pad;page_free(p);}
}
/* Клод: учёт для строки HMM2 MEMF (hmm_video.c): байты крупных блоков (>256 Б) сейчас и в пике, их число. */
size_t hmm_heap_big_bytes,hmm_heap_big_peak,hmm_heap_big_count;
static unsigned page_total[sizeof(capacities)/sizeof(*capacities)];
extern void hmm_cache_trim(void);
static void page_unlink(page *p){
    if(p->prev)p->prev->next=p->next;else pages[p->kind]=p->next;
    if(p->next)p->next->prev=p->prev;
    p->next=p->prev=0;
}
static void page_link(page *p){
    p->prev=0;p->next=pages[p->kind];if(p->next)p->next->prev=p;pages[p->kind]=p;
}
static void *allocate(size_t n){
    if(n<=256){
        unsigned k=0;while(capacities[k]<n)++k;
        page *p=pages[k];
        if(!p){
            p=spare_take(SMALL_PAGE_BYTES,0);
            if(!p){
                /* Codex: свободная страница Draw может быть меньше штатных 2 КиБ.
                 * Её реальный размер хранится в заголовке; достаточно двух объектов класса. */
                void *render=hmm_gpu_heap_page(sizeof(page)+2*(capacities[k]+sizeof(header)));
                if(render){header *h=(header*)render-1;
                    /* Клод (178): страница Draw из средней кучи (ядро отказало, medium_find) — заголовок её блока остаётся на месте:
                     * средняя куча по нему видит, что блок занят. Прежним путём страница легла бы на заголовок, и page->prev, равный
                     * нулю, сделал бы блок «свободным» — Unreal NG, тест 178b: memory fault в Sequence<Draw>::push_back. */
                    if(h->h.owner==MEDIUM_OWNER){hmm_heap_big_bytes-=h->h.size;--hmm_heap_big_count;p=(page*)render;p->pad=(unsigned)h->h.size;}
                    else {const size_t bytes=pooled(h->h.owner)?((uintptr_t)h->h.owner&~(uintptr_t)7):h->h.size+sizeof(header);
                    hmm_heap_big_bytes-=h->h.size;--hmm_heap_big_count;p=(page*)h;p->pad=(unsigned)bytes;}}
                else {p=hmm_core->alloc(SMALL_PAGE_BYTES,ZM_MEM_PSRAM);
                    // Клод (178): ядро отказало — страница из средней кучи (page_free вернёт её туда же).
                    if(!p){header *m=medium_find(SMALL_PAGE_BYTES,1);if(!m)return 0;p=(page*)(m+1);}
                    p->pad=SMALL_PAGE_BYTES;}
                hmm_heap_small_bytes+=p->pad;
            }
            p->kind=k;p->count=0;p->available=0;page_link(p);++page_total[k];
            const unsigned stride=capacities[k]+sizeof(header);
            for(unsigned offset=sizeof(page);offset+stride<=p->pad;offset+=stride){
                header *h=(header*)((uint8_t*)p+offset);h->h.owner=p;void *v=h+1;
                *(void**)v=p->available;p->available=v;
            }
        }
        void *v=p->available;p->available=*(void**)v;++p->count;
        if(!p->available)page_unlink(p);
        ((header*)v-1)->h.size=n;return v;
    }
    if(n>SIZE_MAX-sizeof(header))return 0;
    header *h=medium_take(n);
    if(!h&&n>=300*1024){h=hmm_scratch_take(n+sizeof(header));if(h)h->h.owner=SCRATCH_OWNER;}
    if(!h){page *p=spare_take(n+sizeof(header),1);if(p){const size_t bytes=p->pad;hmm_heap_small_bytes-=bytes;h=(header*)p;h->h.owner=(page*)(uintptr_t)(bytes|3u);}}
    if(!h){h=hmm_core->alloc(n+sizeof(header),ZM_MEM_PSRAM);if(h)h->h.owner=0;}
    // Клод (178): ядро отказало — любой отрезок средней кучи, и отслуживший тоже (мелочь и блоки больше 64 КиБ сюда — только так).
    if(!h&&n>256)h=medium_find(n,1);
    if(!h)return 0;
    hmm_heap_big_bytes+=n;++hmm_heap_big_count;if(hmm_heap_big_bytes>hmm_heap_big_peak)hmm_heap_big_peak=hmm_heap_big_bytes;
    h->h.size=n;return h+1;
}
/* Клод: при первых отказах пишем в журнал, сколько страниц мелких объектов занято по классам.
 * noinline: строка журнала не должна увеличивать кадр стека самого malloc. */
__attribute__((noinline)) static void report_pages(size_t n){
    static unsigned reports;if(reports>=4)return;++reports;
    /* Клод (175): самый большой цельный кусок PSRAM ядра — двоичным поиском пробных выделений (с точностью 256 байт):
     * видно, дробление это или нехватка. Только в первых четырёх отчётах. */
    size_t lo=0,hi=n+sizeof(header);
    while(hi-lo>256){size_t mid=lo+(hi-lo)/2;void *probe=hmm_core->alloc(mid,ZM_MEM_PSRAM);if(probe){hmm_core->free(probe);lo=mid;}else hi=mid;}
    // Клод (178): mid~ — самый большой свободный блок средней кучи, seg= — её объём, КиБ.
    char text[200];int at=snprintf(text,sizeof(text),"HMM2 HEAP: request=%u largest~%u mid~%u seg=%u pages",(unsigned)n,(unsigned)lo,
        (unsigned)medium_largest(),(unsigned)(hmm_heap_segments_bytes()>>10));
    for(unsigned k=0;k<sizeof(capacities)/sizeof(*capacities)&&at>0&&at<(int)sizeof(text);k++){
        at+=snprintf(text+at,sizeof(text)-at," %u:%u",capacities[k],page_total[k]);
    }
    hmm_log(text);
}
/* Клод: пустые страницы про запас отдаются перед сбросом кэшей. */
static void release_spare_pages(void){
    while(spare_pages){page *p=spare_pages;spare_pages=p->next;hmm_heap_small_bytes-=p->pad;page_free(p);}spare_count=0;
}
extern void hmm_cache_last_resort(void);
extern unsigned hmm_audio_pool_rescue(void);
extern unsigned hmm_world_cache_rescue(void);
/* Клод (176): окончательный отказ — размер запроса и свободная PSRAM, первые восемь. На плате 05.12 (175) четыре отчёта report_pages
 * ушли на ранние отказы, и размер запроса, уронившего игру, остался неизвестен. Без пробных выделений. */
/* Клод (05.12.2026, сборка 177): плюс самый большой цельный кусок (пробами, как report_pages) и три адреса возврата из malloc с anchor
 * (адрес самого malloc) для ra_lookup.py. На плате 05.12 (176) отказ request=307200 при 450 КБ свободных — кто просил, журнал не сказал.
 * Адреса берутся только на пути отказа: __builtin_return_address(1..2) сбрасывает окна регистров, на обычном пути это дорого. */
/* Клод (178): свободная память в момент отказа — нехватка это или дробление. Ядро: жадно занимаются самые большие куски
 * (двоичный поиск, до 96 кусков, пока кусок не меньше 1 КиБ), сумма и число, затем всё отдаётся. Средняя куча: сумма свободных блоков. */
static size_t core_free_estimate(unsigned *count){
    void *chain=0;size_t total=0;unsigned k=0;
    for(;k<96;k++){
        size_t lo=0,hi=8u<<20;
        while(hi-lo>256){size_t mid=lo+(hi-lo)/2;void *probe=hmm_core->alloc(mid,ZM_MEM_PSRAM);if(probe){hmm_core->free(probe);lo=mid;}else hi=mid;}
        if(lo<1024)break;
        void *q=hmm_core->alloc(lo,ZM_MEM_PSRAM);if(!q)break;
        *(void**)q=chain;chain=q;total+=lo;
    }
    while(chain){void *next=*(void**)chain;hmm_core->free(chain);chain=next;}
    *count=k;return total;
}
static size_t medium_free(void){
    size_t sum=0;
    for(unsigned i=0;i<segment_count;i++){const segment *s=&segments[i];
        for(uint8_t *p=s->base;p<s->base+s->bytes;){const medium_block *b=(const medium_block*)p;if(!b->h.h.size)sum+=b->span;p+=b->span;}}
    return sum;
}
__attribute__((noinline)) static void report_failed(size_t n,void *r0,void *r1,void *r2){
    static unsigned reports;if(reports>=8)return;++reports;
    size_t lo=0,hi=n+sizeof(header);
    while(hi-lo>256){size_t mid=lo+(hi-lo)/2;void *probe=hmm_core->alloc(mid,ZM_MEM_PSRAM);if(probe){hmm_core->free(probe);lo=mid;}else hi=mid;}
    char text[176];snprintf(text,sizeof(text),"HMM2 HEAP failed: request=%u largest~%u mid~%u ra=%p %p %p anchor=%p",(unsigned)n,(unsigned)lo,
        (unsigned)medium_largest(),r0,r1,r2,(void*)&malloc);
    hmm_log(text);
    if(reports<=2){unsigned pieces;const size_t core=core_free_estimate(&pieces);
        snprintf(text,sizeof(text),"HMM2 HEAP free: core~%u in %u pieces>=1K, mid free %u of %u seg",(unsigned)core,pieces,
            (unsigned)medium_free(),(unsigned)hmm_heap_segments_bytes());
        hmm_log(text);}
}
/* Codex: отказ отдаёт свободные страницы рендера; области кэшей мира сохраняются.
 * Последняя попытка больше не превращает рабочую арену спрайтов в невосстановимый резерв.
 * Клод (05.12.2026, сборка 175): после сброса кэшей — область звуков, 192 КиБ одним куском (hmm_audio_pool_rescue). На плате
 * раздробленная куча не дала 20736 байт при 259 КБ свободных, и вход во второй бой упал с bad_alloc. */
/* Клод (05.12.2026, сборка 176): затем постоянная область мира, ~660 КиБ одним куском (hmm_world_cache_rescue): на плате 05.12 второй
 * бой съел и область звуков, окно итогов боя не поместилось. Если её кадры заняты текущей операцией — отдаётся в начале следующей. */
/* Клод (06.12.2026, сборка 178): запрос от 64 КиБ после сброса кэшей берёт окно в арене спрайтов (hmm_scratch_take) — раньше, чем
 * отдаются область звуков и петли. Так полноэкранные CPU-пиксели (StoredSprite::image, 307200 Б на плате 06.12) и окно итогов боя
 * (SURDRBKG 204680, WINLOSE 290928 на плате 05.12) не ищут цельный кусок в раздробленной куче. Окно одно; оно живёт до free. */
static void *scratch_alloc(size_t n){
    if(n<64*1024||n>SIZE_MAX-sizeof(header))return 0;
    header *h=hmm_scratch_take(n+sizeof(header));if(!h)return 0;
    h->h.owner=SCRATCH_OWNER;h->h.size=n;
    hmm_heap_big_bytes+=n;++hmm_heap_big_count;if(hmm_heap_big_bytes>hmm_heap_big_peak)hmm_heap_big_peak=hmm_heap_big_bytes;
    return h+1;
}
/* Клод (178): ступени мира теперь две (hmm_world_cache_rescue отдаёт по одной за вызов): петли с распаковщиком, затем арена. */
void *malloc(size_t n){void *p=allocate(n?n:1);if(!p){report_pages(n);release_spare_pages();hmm_cache_trim();p=allocate(n?n:1);
    if(!p)p=scratch_alloc(n);
    if(!p&&hmm_audio_pool_rescue())p=allocate(n?n:1);
    if(!p&&hmm_world_cache_rescue())p=allocate(n?n:1);
    if(!p)p=scratch_alloc(n);
    if(!p&&hmm_world_cache_rescue())p=allocate(n?n:1);
    if(!p){hmm_cache_last_resort();p=allocate(n?n:1);if(!p)report_failed(n,__builtin_return_address(0),__builtin_return_address(1),__builtin_return_address(2));}}return p;}
void free(void *v){
    if(!v)return;header *h=(header*)v-1;page *p=h->h.owner;
    if(!p||p==MEDIUM_OWNER||p==SCRATCH_OWNER||pooled(p)){hmm_heap_big_bytes-=h->h.size;--hmm_heap_big_count;
        if(p==MEDIUM_OWNER)medium_give(h);else if(p==SCRATCH_OWNER)hmm_scratch_give();
        else if(pooled(p)){const size_t bytes=(uintptr_t)p&~(uintptr_t)7;page *v=(page*)h;v->pad=(unsigned)bytes;hmm_heap_small_bytes+=bytes;spare_give(v);}
        else hmm_core->free(h);return;}
    if(!p->available)page_link(p);
    *(void**)v=p->available;p->available=v;
    if(--p->count==0){page_unlink(p);--page_total[p->kind];
        spare_give(p);}
}
void *realloc(void *p,size_t n){
    if(!p)return malloc(n);if(!n){free(p);return 0;}header *h=(header*)p-1;
    if(h->h.owner==MEDIUM_OWNER||h->h.owner==SCRATCH_OWNER||pooled(h->h.owner)){if(n<=h->h.size)return p;}
    else if(h->h.owner&&n<=capacities[h->h.owner->kind]){h->h.size=n;return p;}
    void *q=malloc(n);if(q){memcpy(q,p,n<h->h.size?n:h->h.size);free(p);}return q;
}
void *calloc(size_t n,size_t size){if(size&&n>SIZE_MAX/size)return 0;size_t bytes=n*size;void*p=malloc(bytes);if(p)memset(p,0,bytes);return p;}
/* Codex: число страниц мелких объектов по 2 КиБ — для строки HMM2 MEMF. */
unsigned hmm_heap_small_pages(void){unsigned n=spare_count;for(unsigned k=0;k<sizeof(capacities)/sizeof(*capacities);k++)n+=page_total[k];return n;}
