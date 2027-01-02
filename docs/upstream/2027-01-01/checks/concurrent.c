#include <pthread.h>
#include <stdlib.h>

enum { Count = 8 };
typedef int (*Callback)(int);
typedef struct {
    Callback callback;
    int index, result;
} Call;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate = PTHREAD_COND_INITIALIZER;
static int ready;
static void *invoke(void *arg) {
    Call *call = arg;
    pthread_mutex_lock(&mutex);
    if (++ready == Count)
        pthread_cond_broadcast(&gate);
    while (ready < Count)
        pthread_cond_wait(&gate, &mutex);
    pthread_mutex_unlock(&mutex);
    call->result = call->callback(call->index);
    return NULL;
}

/* A single worker calls this function once per batch. */
int joinEight(Callback callback) {
    pthread_t threads[Count];
    Call calls[Count];
    int count = 0;
    ready = 0;
    for (int i = 0; i < Count; i++) {
        calls[i] = (Call){callback, i, 0};
        if (pthread_create(&threads[i], NULL, invoke, calls + i)) {
            pthread_mutex_lock(&mutex);
            ready = Count;
            pthread_cond_broadcast(&gate);
            pthread_mutex_unlock(&mutex);
            break;
        }
        count++;
    }
    int correct = 0;
    for (int i = 0; i < count; i++) {
        if (pthread_join(threads[i], NULL))
            abort();
        if (calls[i].result == i + 1)
            correct++;
    }
    return correct;
}
