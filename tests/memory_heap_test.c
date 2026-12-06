/* Codex: исходный выделитель проверяется с подменой только ядра VDAC4.
 * Содержимое живых блоков проверяется после каждого перемешанного действия. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZM_MEM_PSRAM 0
static unsigned core_calls,fail_core;
static void *core_alloc(size_t n,int caps){(void)caps;++core_calls;return fail_core?NULL:malloc(n);}
static struct {void *(*alloc)(size_t,int);void (*test_free)(void*);} mock_core={core_alloc,free};
#define hmm_core (&mock_core)
static void hmm_log(const char *s){(void)s;}
void hmm_cache_trim(void){}
void hmm_cache_last_resort(void){}
// Клод (175): подмена отдачи области звуков: rescue_bytes — сколько «отдаётся», и после неё ядро снова даёт память.
static unsigned rescue_calls,rescue_bytes;
unsigned hmm_audio_pool_rescue(void){++rescue_calls;if(!rescue_bytes)return 0;const unsigned n=rescue_bytes;rescue_bytes=0;fail_core=0;return n;}
// Клод (176): подмена отдачи области мира — второй этап после области звуков.
// Клод (178): world_skip — сколько ближайших вызовов ничего не отдают (первая ступень, петли, отложена или пуста).
static unsigned world_calls,world_bytes,world_skip;
unsigned hmm_world_cache_rescue(void){++world_calls;if(world_skip){--world_skip;return 0;}if(!world_bytes)return 0;const unsigned n=world_bytes;world_bytes=0;fail_core=0;return n;}
static uint64_t scratch[40000];static unsigned scratch_enabled,scratch_busy;
static void *donation;
void *hmm_gpu_heap_page(size_t n){void *p=donation;if(p){assert(n<=3328);donation=NULL;}return p;}
void *hmm_scratch_take(size_t n){if(!scratch_enabled||scratch_busy||n>sizeof(scratch))return NULL;scratch_busy=1;return scratch;}
void hmm_scratch_give(void){assert(scratch_busy);scratch_busy=0;}
#include "memory_heap_impl.inc"
typedef struct {unsigned char *ptr;size_t size;unsigned char value;} Live;
static Live live[96];
static uint32_t rng=0x452781;
static unsigned next_random(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void verify(void){
    size_t sum=0;unsigned blocks=0;
    for(unsigned i=0;i<96;++i){
        Live *v=live+i;if(!v->ptr)continue;
        assert(((uintptr_t)v->ptr&7)==0);
        for(size_t j=0;j<v->size;++j)assert(v->ptr[j]==v->value);
        for(unsigned k=i+1;k<96;++k)if(live[k].ptr)assert((uintptr_t)v->ptr+v->size<=(uintptr_t)live[k].ptr||(uintptr_t)live[k].ptr+live[k].size<=(uintptr_t)v->ptr);
    }
    for(uint8_t *p=medium_region;p<medium_region+MEDIUM_BYTES;){
        medium_block *b=(medium_block*)p;assert(b->span>=sizeof(*b)&&!(b->span&7));
        assert(p+b->span<=medium_region+MEDIUM_BYTES);sum+=b->h.h.size;p+=b->span;++blocks;
    }
    assert(sum==hmm_heap_mid_bytes&&blocks<64);
}
int main(void){
    hmm_heap_plan();assert(medium_region);unsigned calls=core_calls;hmm_heap_plan();assert(calls==core_calls);
    void *a=test_malloc(20348),*b=test_malloc(32768),*c=test_malloc(8192);
    assert(a&&b&&c&&core_calls==calls);test_free(b);test_free(a);test_free(c);
    assert(((medium_block*)medium_region)->span==MEDIUM_BYTES&&!hmm_heap_mid_bytes);
    // Codex: пик живых снимков 91 плюс новый снимок не должен обращаться к
    // фрагментированной куче ядра. Старые 88 КиБ не вмещали эту комбинацию.
    a=test_malloc(20480);b=test_malloc(32768);c=test_malloc(30792);assert(a&&b&&c);
    calls=core_calls;fail_core=1;void *snapshot=test_malloc(9800);assert(snapshot&&core_calls==calls);
    test_free(snapshot);test_free(a);test_free(b);test_free(c);fail_core=0;
    assert(((medium_block*)medium_region)->span==MEDIUM_BYTES&&!hmm_heap_mid_bytes);
    for(unsigned step=0;step<20000;++step){
        Live *v=live+next_random()%96;
        if(v->ptr){
            if(next_random()%3){test_free(v->ptr);v->ptr=NULL;}
            else {size_t n=1+next_random()%70000;unsigned char *q=test_realloc(v->ptr,n);assert(q);for(size_t j=0;j<(n<v->size?n:v->size);++j)assert(q[j]==v->value);v->ptr=q;v->size=n;memset(q,v->value,n);}
        }else {v->size=1+next_random()%70000;v->value=(unsigned char)next_random();v->ptr=test_malloc(v->size);assert(v->ptr);memset(v->ptr,v->value,v->size);}
        verify();
    }
    for(unsigned i=0;i<96;++i)test_free(live[i].ptr);
    assert(!hmm_heap_mid_bytes&&!hmm_heap_big_bytes&&!hmm_heap_big_count);
    assert(((medium_block*)medium_region)->span==MEDIUM_BYTES);
    for(unsigned kind=0;kind<sizeof(capacities)/sizeof(*capacities);++kind){
        unsigned char *items[512];const unsigned n=capacities[kind];
        for(unsigned i=0;i<512;++i){items[i]=test_malloc(n);assert(items[i]);memset(items[i],i,n);}
        for(unsigned i=1;i<512;i+=2)test_free(items[i]);
        for(unsigned i=0;i<512;i+=2)for(unsigned j=0;j<n;++j)assert(items[i][j]==(unsigned char)i);
        for(unsigned i=1;i<512;i+=2){items[i]=test_malloc(n);assert(items[i]);memset(items[i],i,n);}
        for(unsigned i=0;i<512;++i){for(unsigned j=0;j<n;++j)assert(items[i][j]==(unsigned char)i);test_free(items[i]);}
    }
    calls=core_calls;fail_core=1;
    for(unsigned repeat=0;repeat<1000;++repeat)for(unsigned kind=0;kind<sizeof(capacities)/sizeof(*capacities);++kind){
        void *items[4];for(unsigned i=0;i<4;++i){items[i]=test_malloc(capacities[kind]);assert(items[i]);}
        for(unsigned i=0;i<4;++i)test_free(items[i]);
    }
    assert(core_calls==calls&&spare_count<=4);fail_core=0;
    release_spare_pages();assert(!hmm_heap_small_pages());
    a=test_calloc(2,10000);assert(a);for(unsigned i=0;i<20000;++i)assert(!((unsigned char*)a)[i]);
    fail_core=1;assert(!test_realloc(a,100000));assert(test_realloc(a,100)==a);test_free(a);fail_core=0;
    scratch_enabled=1;calls=core_calls;a=test_malloc(307200);assert(a&&scratch_busy&&core_calls==calls);
    memset(a,0x5a,307200);assert(test_realloc(a,300000)==a);
    fail_core=1;assert(!test_malloc(307200));for(unsigned i=0;i<300000;++i)assert(((unsigned char*)a)[i]==0x5a);fail_core=0;
    test_free(a);assert(!scratch_busy&&!hmm_heap_big_bytes&&!hmm_heap_big_count);
    assert(!test_calloc(SIZE_MAX,2));release_spare_pages();
    // Codex: бывшая страница Draw меняет назначение без единого обращения к ядру.
    donation=test_malloc(3328);assert(donation);calls=core_calls;fail_core=1;
    void *small[4];for(unsigned i=0;i<4;++i){small[i]=test_malloc(128);assert(small[i]);memset(small[i],i+1,128);}
    assert(!donation&&core_calls==calls);for(unsigned i=0;i<4;++i)test_free(small[i]);
    // Codex: постоянный буфер 2 КиБ не забирает слишком большую страницу;
    // она остаётся доступна следующему запросу 3 КиБ без работающей кучи ядра.
    fail_core=0;void *palette=test_malloc(2048);assert(palette&&((header*)palette-1)->h.owner==0&&spare_count==1);
    test_free(palette);fail_core=1;calls=core_calls;
    a=test_malloc(3000);assert(a&&core_calls==calls);memset(a,0x59,3000);assert(test_realloc(a,2900)==a);test_free(a);
    a=test_malloc(192);assert(a&&core_calls==calls);test_free(a);fail_core=0;
    release_spare_pages();assert(!hmm_heap_small_bytes&&!hmm_heap_big_bytes&&!hmm_heap_big_count);free(medium_region);
    // Клод (178): область 104 КиБ — отрезок 0 средней кучи; тест отдал её сам, отрезков больше нет.
    medium_region=NULL;segment_count=0;
    // Клод (175): отказ ядра после сброса кэшей — malloc просит область звуков и повторяет; без неё возвращает 0.
    // Клод (178): здесь окна арены нет — ступени мира две, и обе пусты.
    scratch_enabled=0;
    fail_core=1;rescue_calls=0;rescue_bytes=0;world_calls=0;world_bytes=0;assert(!test_malloc(70000)&&rescue_calls==1&&world_calls==2);
    fail_core=1;rescue_bytes=196608;a=test_malloc(70000);assert(a&&rescue_calls==2&&world_calls==2&&!fail_core);test_free(a);
    // Клод (176): область звуков уже отдана — запрос проходит после отдачи области мира; при успехе звука мир не трогается.
    fail_core=1;rescue_bytes=0;world_bytes=678912;a=test_malloc(70000);assert(a&&rescue_calls==3&&world_calls==3&&!fail_core);test_free(a);
    // Клод (178): первая ступень мира (петли) ничего не дала — вторая (арена) отдаёт, запрос проходит.
    fail_core=1;world_skip=1;world_bytes=393216;a=test_malloc(70000);assert(a&&rescue_calls==4&&world_calls==5&&!fail_core);test_free(a);
    // Клод (178): запрос от 64 КиБ берёт окно арены раньше звука и мира; меньший окно не трогает и идёт к звуку.
    scratch_enabled=1;fail_core=1;rescue_bytes=196608;world_bytes=0;
    a=test_malloc(70000);assert(a&&scratch_busy&&rescue_calls==4&&world_calls==5&&fail_core);memset(a,0x6b,70000);
    void *small3k=test_malloc(3000);assert(small3k&&!fail_core&&rescue_calls==5&&world_calls==5);
    test_free(small3k);test_free(a);assert(!scratch_busy&&!hmm_heap_big_bytes);
    // Клод (178): подаренные отрезки. Ядро отказывает во всём; окна арены нет.
    scratch_enabled=0;fail_core=1;rescue_bytes=0;world_bytes=0;release_spare_pages();
    assert(!test_malloc(20736));
    // невыровненный блок: начало отрезка — на 8, освобождать — исходный указатель
    uint8_t *odd=malloc(16384+4);assert(odd&&hmm_heap_donate(odd+4,16384)&&segments[0].base==odd+8&&segments[0].block==odd+4);
    segment_count=0;free(odd);
    uint8_t *pool=malloc(196608);assert(pool);
    assert(!hmm_heap_donate(pool,4096)&&hmm_heap_donate(pool,196608)&&segment_count==1);
    // средний запрос — из отрезка, без ядра
    calls=core_calls;void *m1=test_malloc(20736),*m2=test_malloc(34992);assert(m1&&m2&&core_calls==calls);memset(m1,0x11,20736);memset(m2,0x22,34992);
    // мелкий (257..4095) и объект страницы — только когда ядро отказало, тоже из отрезка
    void *s1=test_malloc(3000);assert(s1&&medium_segment(s1));memset(s1,0x33,3000);
    void *o1=test_malloc(128);assert(o1&&medium_segment(o1));memset(o1,0x44,128);
    // больше 64 КиБ — тоже, когда ядро отказало
    void *big=test_malloc(100000);assert(big&&medium_segment(big));memset(big,0x55,100000);
    for(unsigned i=0;i<20736;++i)assert(((uint8_t*)m1)[i]==0x11);
    for(unsigned i=0;i<34992;++i)assert(((uint8_t*)m2)[i]==0x22);
    test_free(big);test_free(m1);test_free(s1);test_free(o1);release_spare_pages();
    // конец мира: отрезок с живым блоком отслуживает, обычный запрос его обходит, а при отказе ядра берёт
    hmm_heap_world_end();assert(segment_count==1&&segments[0].retired);
    fail_core=0;calls=core_calls;m1=test_malloc(20736);assert(m1&&!medium_segment(m1)&&core_calls==calls+1);test_free(m1);
    fail_core=1;m1=test_malloc(20736);assert(m1&&medium_segment(m1));test_free(m1);
    // последний живой блок ушёл — отрезок отдан ядру
    test_free(m2);assert(segment_count==0&&!hmm_heap_mid_bytes);
    // пустой подаренный отрезок уходит в конце мира сразу; план нового мира возвращает отслужившие в строй
    pool=malloc(196608);assert(hmm_heap_donate(pool,196608));
    uint8_t *arena=malloc(393216);assert(hmm_heap_donate(arena,393216)&&segment_count==2);
    m1=test_malloc(307200);assert(m1&&medium_segment(m1)==&segments[1]);
    hmm_heap_world_end();assert(segment_count==1&&segments[0].retired);
    medium_region=(uint8_t*)1;hmm_heap_plan();assert(!segments[0].retired);medium_region=NULL;
    hmm_heap_world_end();test_free(m1);assert(segment_count==0);
    fail_core=0;assert(!hmm_heap_mid_bytes&&!hmm_heap_big_bytes&&!hmm_heap_big_count);
    // Клод (178): свободная страница Draw из средней кучи становится страницей объектов — заголовок её блока цел, блок занят.
    pool=malloc(196608);assert(hmm_heap_donate(pool,196608));fail_core=1;release_spare_pages();
    donation=test_malloc(1664);assert(donation&&medium_segment(donation));
    {header *dh=(header*)donation-1;void *obj=test_malloc(128);assert(obj&&!donation&&dh->h.owner==MEDIUM_OWNER&&dh->h.size==1664);
     memset(obj,0x66,128);void *mid=test_malloc(20000);assert(mid);memset(mid,0x77,20000);
     assert((uint8_t*)mid+20000<=(uint8_t*)dh||(uint8_t*)mid>=(uint8_t*)(dh+1)+1664);
     for(unsigned i=0;i<128;++i)assert(((uint8_t*)obj)[i]==0x66);
     test_free(obj);release_spare_pages();test_free(mid);}
    assert(((medium_block*)segments[0].base)->span==segments[0].bytes&&!hmm_heap_mid_bytes);
    hmm_heap_world_end();assert(segment_count==0);fail_core=0;
    printf("Heap: 20000 mixed operations, data preservation, realloc failure, coalescing OK; medium peak=%zu\n",hmm_heap_mid_peak);
}
