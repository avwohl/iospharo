/* Link with ../join.c so both probes exercise the same pthread_join. */
#include <pthread.h>

typedef int (*Callback)(int);
extern int callAndJoin(Callback fn, int n);

static pthread_t vm, worker;

void recordVM(void) { vm = pthread_self(); }
int isOnVM(void) { return pthread_equal(vm, pthread_self()) != 0; }
int identifyWorker(void) {
    worker = pthread_self();
    return !isOnVM();
}
int isOnWorker(void) { return pthread_equal(worker, pthread_self()) != 0; }
int simple(int n) { return isOnWorker() ? n + 1 : -1; }
int inlineCallback(Callback fn, int n) { return isOnWorker() ? fn(n) : -1; }

/* Reuse one callback. Nothing in the signature of callStored predicts a join. */
static Callback stored;
static int joinNext;

void saveOnly(Callback fn) { stored = fn; }
int callStored(void) {
    if (!isOnWorker() || !stored) return -1;
    joinNext = !joinNext;
    return joinNext ? stored(20) : callAndJoin(stored, 41);
}

/* One subscription at a time. Force each order without timing sleeps. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static Callback subscription;
static int entered, proceed, answer;

static void *deliver(void *unused) {
    (void)unused;
    pthread_mutex_lock(&lock);
    while (!proceed) pthread_cond_wait(&changed, &lock);
    Callback fn = subscription;
    pthread_mutex_unlock(&lock);

    int result = fn(41);
    pthread_mutex_lock(&lock);
    answer = result;
    pthread_mutex_unlock(&lock);
    return NULL;
}

int subscribe(Callback fn, int after) {
    pthread_t child;
    if (!isOnWorker()) return -1;
    pthread_mutex_lock(&lock);
    subscription = fn;
    entered = answer = 0;
    proceed = !after;
    if (pthread_create(&child, NULL, deliver, NULL)) {
        pthread_mutex_unlock(&lock);
        return -2;
    }
    pthread_detach(child);
    while (!after && !entered) pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
    return 1;
}

/* These are VM thread observations. The worker may be in subscribe. */
void markEntered(void) {
    pthread_mutex_lock(&lock);
    entered = 1;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&lock);
}

void releaseChild(void) {
    pthread_mutex_lock(&lock);
    proceed = 1;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&lock);
}

int delivered(void) {
    pthread_mutex_lock(&lock);
    int result = answer;
    pthread_mutex_unlock(&lock);
    return result;
}
