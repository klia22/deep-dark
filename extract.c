#include <stdio.h>
//gcc extract.c -o extract
int main() {
    FILE *fptr;
    fptr = fopen("t.txt", "r"); //change to output file name
    long long seed, score;
    int x,z;
    while (fscanf(fptr, "seed  %lld score %lld  coords: %d,%d\n",&seed, &score, &x, &z) == 4) {
        printf("%lld %d %d -64\n",seed,x,z);
    }
    fflush(fptr);
}
