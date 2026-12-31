#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <stdatomic.h>

typedef int (*Callback)(int);
static Callback callback;
static int delay;
static _Atomic int completed;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static int started;

static void *deliver(void *unused) {
    (void)unused;
    pthread_mutex_lock(&mutex);
    started = 1;
    pthread_cond_signal(&ready);
    pthread_mutex_unlock(&mutex);
    if (delay) usleep(150000);
    fprintf(stderr, "C starts callback\n");
    int result = callback(41);
    fprintf(stderr, "C received %d\n", result);
    atomic_store(&completed, result);
    return NULL;
}

int subscribe(Callback fn, int after) {
    pthread_t t;
    callback = fn;
    delay = after;
    started = 0;
    atomic_store(&completed, 0);
    pthread_mutex_lock(&mutex);
    if (pthread_create(&t, NULL, deliver, NULL)) {
        pthread_mutex_unlock(&mutex);
        return -1;
    }
    pthread_detach(t);
    while (!started) pthread_cond_wait(&ready, &mutex);
    pthread_mutex_unlock(&mutex);
    if (!after) usleep(150000);
    fprintf(stderr, "C returns from subscribe\n");
    return 1;
}

int callbackAnswer(void) { return atomic_load(&completed); }
