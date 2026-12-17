#include "sb_noise.h"
#include "crunch.h"
#include <stdio.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
// gcc dark.c crunch.c sb_noise.c cubiomes/libcubiomes.a -O3 -pthread -lm -fwrapv -o dark

#define MAX_MATCHES 10000
#define REPORT_INTERVAL UINT64_C(10000000000)
#define SEED_START UINT64_C(1000000000000)
#define SEED_LIMIT UINT64_C(1000000000000)
#define THREADS 15
#define MIN_SIZE 9000
#define A_MIN 7
enum { THREAD_COUNT = 15 };
time_t start;
typedef struct {
    atomic_uint_fast64_t checked;
    atomic_uint_fast64_t matches;
    atomic_bool stop;
    uint64_t end_seed;
    pthread_mutex_t report_mutex;
} Reporter;
typedef struct {
    Reporter *reporter;
    uint64_t thread_index;
} Worker;

int deep_dark_(sbNoise* noise, int x, int z) { 
    if (sb_octave_int_sum(noise, NP_EROSION, 3, 'B', x,z) > -3750) return 0;
    if (sb_octave_int_sum(noise, NP_CONTINENTALNESS, 3, 'B', x,z) < -500) return 0;
    return 1;
}

int erosion_A(sbNoise* noise, int x, int z) { 
    int sum = 0;
    sum += sb_octave_int_uncached(noise, NP_EROSION, 0,'A', x, z);
    sum += sb_octave_int_uncached(noise, NP_EROSION, 1,'A', x, z);
    return sum;
}

int cont_A(sbNoise* noise, int x, int z) { 
    int sum = 0;
    sum += sb_octave_int_uncached(noise, NP_CONTINENTALNESS, 0,'A', x, z);
    sum += sb_octave_int_uncached(noise, NP_CONTINENTALNESS, 1,'A', x, z);
    sum += sb_octave_int_uncached(noise, NP_CONTINENTALNESS, 2,'A', x, z);
    sum += sb_octave_int_uncached(noise, NP_CONTINENTALNESS, 3,'A', x, z);
    return sum;
}

int valid_A(sbNoise* noise, int x, int z) {
    if (erosion_A(noise,x,z) > -3750) return 0;
    //if (cont_A(noise,x,z) < -2000) return 0;
    return 1;
}

int both_valid(sbNoise* noise, int x, int z) {
    if (erosion_A(noise,x,z) > -3000) return 0;
    //if (cont_A(noise,x,z) < -4000) return 0;
    return 1;
}

int good_erosion(sbNoise *noise, int x, int z) {
    if (sb_octave_int_sum(noise, NP_EROSION, 1, 'B', x,z) > -3750) return 0;
    return 1;
}

int floodfill_(sbNoise *noise, valid is_valid, int x, int z, int step_size, int limit) {
    hash_table *visited = &noise->floodfill_hash;
    if (!is_valid(noise, x,z)) return 0;
    pos q[limit];
    int head = 0, tail = 0;
    int dx[] = {-step_size, step_size, 0, 0};
    int dz[] = {0, 0, -step_size, step_size};
    q[head++] = (pos){x,z};
    setvalue(visited, pos_hash((pos){x, z}), 1);
    while (head > tail) {
        pos cur = q[tail++];
        for (int i = 0; i < 4; i++){
            int cx = dx[i];
            int cz = dz[i];
            if (getvalue(visited, pos_hash((pos){cur.x + cx, cur.z + cz}))
                != (1 << 30)){
                continue;
            }
            if (is_valid(noise, cur.x + cx, cur.z + cz)) {
                if (head >= limit || tail >= limit){
                    return limit;
                }
                setvalue(visited, pos_hash((pos){cur.x + cx, cur.z + cz}), 1);
                q[head++] = (pos){cur.x + cx, cur.z + cz};
            }
            else {
                setvalue(visited, pos_hash((pos){cur.x + cx, cur.z + cz}), 1);
            }
        }
    }
    return head;
}

int pass_seed(uint64_t seed, sbNoise* noise, pos* place) {
    sb_setseed(noise, seed);
    rehash(&noise->floodfill_hash);
    float crunch = crunchiness(noise, NP_EROSION, 0, 'A')+ crunchiness(noise, NP_EROSION, 0, 'B');
    crunch += (crunchiness(noise, NP_EROSION, 1, 'A') + crunchiness(noise, NP_EROSION, 1, 'B'));
    if (crunch > 0.03) return 0;
    pos good[10];
    int cur = 0;
    for (int x = 0; x < 2048*256; x+=2048) {
        for (int z = 0; z < 2048*256; z+=2048) {
            if (getvalue(&noise->floodfill_hash, pos_hash((pos){x, z})) == (1<<30)) {
                int size = floodfill_(noise, valid_A, x, z, 2048, 256);
                if (size >= A_MIN) {
                    good[cur] = (pos){x,z};
                    cur++;
                    if (cur == 10) break;
                }
            }
            if (cur == 10) break;
        }
        if (cur == 10) break;
    }
    if (cur == 10) return 100000;

    int tile = 2048 * 256;
    int times = 57;
    int bestscore = 0;
    pos bestpos;
    for (int q = 0; q < cur; q++) {
        int startx = good[q].x;
        int startz = good[q].z;
        for (int i = -tile * times; i <= tile * times; i+=tile) {
            for (int j = -tile * times; j <= tile * times; j+=tile) {
                int quick_check = floodfill(noise, good_erosion, startx + i, startz + j, 512, 140);
                if (quick_check < 140) continue;
                int size = floodfill(noise, deep_dark_, startx + i, startz + j, 64, 32768);
                if (size > bestscore) {
                    bestscore = size;
                    bestpos = (pos){startx + i, startz + j};
                }
            }
        }
    }
    if (bestscore < MIN_SIZE) return 0;
    *place = bestpos;
    return bestscore;

}






static void *worker(void *arg) {
    Worker *args = arg;
    Reporter *reporter = args->reporter;
    sbNoise seeds;
    sb_init(&seeds, 32768 * 4, 32768 * 4);
    for (uint64_t seed = SEED_START + args->thread_index;
         seed < reporter->end_seed && !atomic_load(&reporter->stop);) {
        pos place = {0,0};
        int result = pass_seed(seed, &seeds, &place);
        if (result > 0) {
            uint64_t match_number = atomic_fetch_add(&reporter->matches, 1) + 1;
            if (match_number <= MAX_MATCHES) {
                pthread_mutex_lock(&reporter->report_mutex);
                printf("seed  %" PRIu64 " score %d  coords: %d,%d\n", seed, result, place.x, place.z);
                pthread_mutex_unlock(&reporter->report_mutex);
            }
            if (match_number >= MAX_MATCHES) atomic_store(&reporter->stop, true);
        }

        uint64_t checked = atomic_fetch_add(&reporter->checked, 1) + 1;
        if (checked % REPORT_INTERVAL == 0) {
            pthread_mutex_lock(&reporter->report_mutex);
            time_t end = time(NULL);
            double seconds = difftime(end, start);
            printf("seeds scanned %" PRIu64 "  Matches: %"PRIu64 "  time:  %.0lf\n",checked, atomic_load(&reporter->matches),seconds);
            pthread_mutex_unlock(&reporter->report_mutex);
        }
        if (reporter->end_seed - seed <= THREAD_COUNT) break;
        seed += THREAD_COUNT;
    }
    free_all(&seeds);
    return NULL;
}

int main() {
    start = time(NULL);
    Reporter reporter;
    atomic_init(&reporter.checked, 0);
    atomic_init(&reporter.matches, 0);
    atomic_init(&reporter.stop, false);
    pthread_mutex_init(&reporter.report_mutex, NULL);
    reporter.end_seed = SEED_START + SEED_LIMIT;
    pthread_t threads[THREADS];
    Worker args[THREADS];
    for (int i = 0; i < THREADS; i++) {
        args[i].reporter = &reporter;
        args[i].thread_index = (uint64_t)i;
        pthread_create(&threads[i], NULL, worker, &args[i]);
    }
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    pthread_mutex_destroy(&reporter.report_mutex);
    return 0;
}
