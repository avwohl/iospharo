#include <pthread.h>
typedef int (*Callback)(int);
typedef struct { Callback fn; int value; } Call;
static void *invoke(void *p) {
    Call *call = p;
    call->value = call->fn(call->value);
    return NULL;
}
int callAndJoin(Callback fn, int n) {
    Call call = {fn, n};
    pthread_t thread;
    if (pthread_create(&thread, NULL, invoke, &call)) return -1;
    if (pthread_join(thread, NULL)) return -2;
    return call.value;
}
