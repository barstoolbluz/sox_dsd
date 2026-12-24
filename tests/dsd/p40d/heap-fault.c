/* Link-local allocation request accounting. Not allocator RSS or DSO internals.
 * Serialized diagnostic execution only; static map excluded from totals. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <inttypes.h>
#define N (1u<<18)
typedef struct {uintptr_t key;size_t size;} slot;
static slot tab[N];
static size_t live,peak,transient,largest,active,peak_active;
static uint64_t requests,unknown_frees,failed;
void *__real_malloc(size_t);
void *__real_calloc(size_t,size_t);
void *__real_realloc(void *,size_t);
void __real_free(void *);
char *__real_strdup(const char *);
static size_t find(uintptr_t k,int insert){
 size_t i=(size_t)((k>>4)*UINT64_C(11400714819323198485))&(N-1),t=N;
 for(size_t n=0;n<N;n++,i=(i+1)&(N-1)){
  if(tab[i].key==k)return i;
  if(tab[i].key==1&&t==N)t=i;
  if(!tab[i].key)return insert&&t!=N?t:i;
 }
 assert(insert&&t!=N);return t;
}
static void add(void*p,size_t n){
 if(!p){++failed;return;}uintptr_t k=(uintptr_t)p;assert(k>1);size_t i=find(k,1);
 assert(tab[i].key!=k&&SIZE_MAX-live>=n);
 tab[i]=(slot){k,n};live+=n;++active;++requests;
 if(live>peak)peak=live;if(active>peak_active)peak_active=active;if(n>largest)largest=n;
 if(live>transient)transient=live;
}
static void del(uintptr_t k){if(!k)return;size_t i=find(k,0);
 if(tab[i].key!=k){++unknown_frees;return;}
 assert(live>=tab[i].size&&active);live-=tab[i].size;--active;tab[i]=(slot){1,0};
}
static unsigned long serial,failat;
__attribute__((constructor)) static void setup(void){const char*s=getenv("FAIL_AT");if(s)failat=strtoul(s,NULL,10);}
static int request(const char *kind,size_t n,void *site){
 ++serial;int inject=serial==failat;
 fprintf(stderr,"ALLOC\t%lu\t%s\t%zu\t%p\t%d\n",serial,kind,n,site,inject);
 if(inject)++failed;
 return inject;
}
void *__wrap_malloc(size_t n){if(request("malloc",n,__builtin_return_address(0)))return NULL;void*p=__real_malloc(n);add(p,n);return p;}
void *__wrap_calloc(size_t n,size_t z){assert(!z||n<=SIZE_MAX/z);if(request("calloc",n*z,__builtin_return_address(0)))return NULL;void*p=__real_calloc(n,z);if(p)add(p,n*z);else ++failed;return p;}
void __wrap_free(void*p){del((uintptr_t)p);__real_free(p);}
void *__wrap_realloc(void*p,size_t n){
 uintptr_t k=(uintptr_t)p;assert(n||!p);
 if(request("realloc",n,__builtin_return_address(0)))return NULL;
 void*q=__real_realloc(p,n);if(!q){++failed;return q;}
 assert(SIZE_MAX-live>=n);size_t coexist=live+n;if(coexist>transient)transient=coexist;
 del(k);add(q,n);return q;
}
char *__wrap_strdup(const char*s){if(request("strdup",strlen(s)+1,__builtin_return_address(0)))return NULL;char*p=__real_strdup(s);add(p,strlen(s)+1);return p;}
__attribute__((destructor)) static void report(void){
 fprintf(stderr,"P37_HEAP requests=%"PRIu64" peak=%zu transient_upper=%zu largest=%zu peak_active=%zu end_live=%zu end_active=%zu unknown_frees=%"PRIu64" failed=%"PRIu64"\n",
 requests,peak,transient,largest,peak_active,live,active,unknown_frees,failed);
}
