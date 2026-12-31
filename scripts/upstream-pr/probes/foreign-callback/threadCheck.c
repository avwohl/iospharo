#include <pthread.h>
#include <stdatomic.h>

typedef int (*Callback)(int);
typedef struct { Callback callback; int value; } Call;
static pthread_t origin;
static _Atomic int calls;

void markVMThread(void) { origin = pthread_self(); }
int onVMThread(void) { return pthread_equal(origin, pthread_self()) != 0; }
int joinCalls(void) { return atomic_load(&calls); }

static void *invoke(void *p) {
    Call *call = p;
    call->value = call->callback(call->value);
    return NULL;
}

int callAndJoin(Callback callback, int n) {
    pthread_t thread;
    Call call = {callback, n};
    atomic_fetch_add(&calls, 1);
    if (onVMThread()) return -3;
    if (pthread_create(&thread, NULL, invoke, &call)) return -1;
    if (pthread_join(thread, NULL)) return -2;
    return call.value;
}
